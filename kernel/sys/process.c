/*********************************************************************************/
/* Module Name:  process.c */
/* Project:      AurixOS */
/*                                                                               */
/* Copyright (c) 2024-2026 Jozef Nagy */
/*                                                                               */
/* This source is subject to the MIT License. */
/* See License.txt in the root of this repository. */
/* All other rights reserved. */
/*                                                                               */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR */
/* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, */
/* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE */
/* AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER */
/* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, */
/* OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE */
/* SOFTWARE. */
/*********************************************************************************/

#include <aurix.h>
#include <arch/cpu/cpu.h>
#include <lib/align.h>
#include <lib/string.h>
#include <mm/heap.h>
#include <mm/pmm.h>
#include <sys/elf.h>
#include <sys/process.h>
#include <sys/scheduler.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

extern void thread_trampoline(void);
extern void enter_usermode(uint64_t entry, uint64_t stack, uint64_t cr3);

static spinlock_t process_manager_lock;
static struct process *process_list;
static struct process *init_process;
static struct process *current_process[CONFIG_CPU_MAX_COUNT];
static pid_t next_pid = 1;
static pid_t next_tid = 1;
static bool process_manager_initialized;

static struct address_space *address_space_create(void)
{
	pagetable *pagemap = create_pagemap();
	if (!pagemap)
		return NULL;

	vctx_t *vctx = vinit(pagemap, 0x1000);
	if (!vctx) {
		destroy_pagemap(pagemap);
		return NULL;
	}

	struct address_space *address_space =
		(struct address_space *)kmalloc(sizeof(*address_space));
	if (!address_space) {
		vdestroy(vctx);
		destroy_pagemap(pagemap);
		return NULL;
	}

	memset(address_space, 0, sizeof(*address_space));
	address_space->pagemap = pagemap;
	address_space->vctx = vctx;
	address_space->refcount = 1;
	spinlock_init(&address_space->lock);
	return address_space;
}

static struct address_space *address_space_create_kernel(void)
{
	struct address_space *address_space =
		(struct address_space *)kmalloc(sizeof(*address_space));
	if (!address_space)
		return NULL;

	memset(address_space, 0, sizeof(*address_space));
	address_space->pagemap = kernel_pm;
	address_space->vctx = kvctx;
	address_space->refcount = 1;
	spinlock_init(&address_space->lock);
	return address_space;
}

static void address_space_acquire(struct address_space *address_space)
{
	if (!address_space)
		return;
	spinlock_acquire(&address_space->lock);
	address_space->refcount++;
	spinlock_release(&address_space->lock);
}

static void address_space_release(struct address_space *address_space)
{
	if (!address_space)
		return;

	spinlock_acquire(&address_space->lock);
	if (address_space->refcount == 0) {
		spinlock_release(&address_space->lock);
		return;
	}
	address_space->refcount--;
	bool destroy = address_space->refcount == 0;
	spinlock_release(&address_space->lock);

	if (!destroy)
		return;

	if (address_space->pagemap != kernel_pm) {
		vdestroy(address_space->vctx);
		destroy_pagemap(address_space->pagemap);
	}
	kfree(address_space);
}

static struct address_space *address_space_copy(
	struct address_space *source)
{
	if (!source)
		return NULL;
	if (source->pagemap == kernel_pm)
		return address_space_create_kernel();

	struct address_space *copy = address_space_create();
	if (!copy)
		return NULL;

	spinlock_acquire(&source->vctx->lock);
	for (vregion_t *region = source->vctx->root; region;
		 region = region->next) {
		if (region->flags & VALLOC_NO_PRESENT) {
			if (!vreserve(copy->vctx, region->start, region->pages,
						  region->flags)) {
				goto failed;
			}
			continue;
		}

		uintptr_t physical =
			(uintptr_t)palloc((size_t)region->pages);
		if (!physical)
			goto failed;

		if (!vadd(copy->vctx, region->start, physical,
				  (size_t)region->pages, region->flags)) {
			pfree((void *)physical, (size_t)region->pages);
			goto failed;
		}

		memcpy((void *)PHYS_TO_VIRT(physical),
			   (void *)PHYS_TO_VIRT(region->phys),
			   region->pages * PAGE_SIZE);
		vregion_t *copy_region = vget(copy->vctx, region->start);
		if (copy_region)
			copy_region->owns_phys = true;
	}
	spinlock_release(&source->vctx->lock);
	return copy;

failed:
	spinlock_release(&source->vctx->lock);
	address_space_release(copy);
	return NULL;
}

static struct signal_state *signal_state_create(void)
{
	struct signal_state *state =
		(struct signal_state *)kmalloc(sizeof(*state));
	if (!state)
		return NULL;

	memset(state, 0, sizeof(*state));
	state->refcount = 1;
	spinlock_init(&state->lock);
	return state;
}

static struct signal_state *signal_state_copy(struct signal_state *source)
{
	struct signal_state *copy = signal_state_create();
	if (!copy)
		return NULL;

	if (source) {
		spinlock_acquire(&source->lock);
		copy->pending = source->pending;
		copy->blocked = source->blocked;
		memcpy(copy->actions, source->actions, sizeof(copy->actions));
		spinlock_release(&source->lock);
	}
	return copy;
}

static void signal_state_acquire(struct signal_state *state)
{
	if (!state)
		return;
	spinlock_acquire(&state->lock);
	state->refcount++;
	spinlock_release(&state->lock);
}

static void signal_state_release(struct signal_state *state)
{
	if (!state)
		return;
	spinlock_acquire(&state->lock);
	if (state->refcount == 0) {
		spinlock_release(&state->lock);
		return;
	}
	state->refcount--;
	bool destroy = state->refcount == 0;
	spinlock_release(&state->lock);
	if (destroy)
		kfree(state);
}

static struct process *process_alloc(struct process *parent,
									 const char *name)
{
	struct process *process =
		(struct process *)kmalloc(sizeof(*process));
	if (!process)
		return NULL;

	memset(process, 0, sizeof(*process));
	spinlock_init(&process->lock);
	process->refcount = 1;
	process->state = PROCESS_STATE_CREATED;
	process->umask = 022;

	spinlock_acquire(&process_manager_lock);
	process->pid = next_pid++;
	process->tgid = process->pid;
	process->ppid = parent ? parent->pid : 0;
	process->parent = parent;
	spinlock_release(&process_manager_lock);

	if (parent) {
		process->uid = parent->uid;
		process->gid = parent->gid;
		process->euid = parent->euid;
		process->egid = parent->egid;
		process->suid = parent->suid;
		process->sgid = parent->sgid;
		process->umask = parent->umask;
		process->pgid = parent->pgid;
		process->sid = parent->sid;
		memcpy(process->limits, parent->limits,
			   sizeof(process->limits));
	}

	if (name)
		strncpy(process->name, name, sizeof(process->name) - 1);
	return process;
}

static void process_add_locked(struct process *process)
{
	process->next = process_list;
	process_list = process;
}

static void process_add_child(struct process *parent,
							  struct process *process)
{
	if (!parent)
		return;
	spinlock_acquire(&parent->lock);
	process->next_sibling = parent->children;
	process->prev_sibling = NULL;
	if (parent->children)
		parent->children->prev_sibling = process;
	parent->children = process;
	spinlock_release(&parent->lock);
}

static void process_remove_child(struct process *process)
{
	struct process *parent = process->parent;
	if (!parent)
		return;

	spinlock_acquire(&parent->lock);
	if (process->prev_sibling)
		process->prev_sibling->next_sibling = process->next_sibling;
	else
		parent->children = process->next_sibling;
	if (process->next_sibling)
		process->next_sibling->prev_sibling = process->prev_sibling;
	process->prev_sibling = NULL;
	process->next_sibling = NULL;
	spinlock_release(&parent->lock);
}

static void process_reparent_children(struct process *process)
{
	struct process *parent = init_process;
	if (!parent || parent == process)
		return;

	spinlock_acquire(&process->lock);
	struct process *child = process->children;
	process->children = NULL;
	spinlock_release(&process->lock);

	while (child) {
		struct process *next = child->next_sibling;
		child->next_sibling = NULL;
		child->prev_sibling = NULL;
		child->ppid = parent->pid;
		child->parent = parent;
		process_add_child(parent, child);
		child = next;
	}
}

static void process_thread_free(struct process_thread *thread)
{
	if (!thread)
		return;
	if (thread->fpu_state_phys)
		pfree((void *)thread->fpu_state_phys, 1);
	if (thread->kernel_stack) {
		pfree((void *)VIRT_TO_PHYS(thread->kernel_stack),
			  PROCESS_KERNEL_STACK_PAGES);
	}
	kfree(thread);
}

static void process_free(struct process *process)
{
	if (!process)
		return;

	struct process_thread *thread = process->threads;
	while (thread) {
		struct process_thread *next = thread->next;
		process_thread_free(thread);
		thread = next;
	}
	address_space_release(process->address_space);
	signal_state_release(process->signals);
	kfree(process);
}

static pid_t process_tid_alloc(void)
{
	spinlock_acquire(&process_manager_lock);
	pid_t tid = next_tid++;
	spinlock_release(&process_manager_lock);
	return tid;
}

struct process_thread *process_thread_create(struct process *process,
											 uintptr_t entry,
											 uintptr_t user_stack,
											 uintptr_t argument)
{
	if (!process || !process->address_space)
		return NULL;

	struct process_thread *thread =
		(struct process_thread *)kmalloc(sizeof(*thread));
	if (!thread)
		return NULL;
	memset(thread, 0, sizeof(*thread));

	uintptr_t kernel_stack =
		(uintptr_t)palloc(PROCESS_KERNEL_STACK_PAGES);
	if (!kernel_stack) {
		kfree(thread);
		return NULL;
	}

	uintptr_t fpu_state_phys = (uintptr_t)palloc(1);
	if (!fpu_state_phys) {
		pfree((void *)kernel_stack, PROCESS_KERNEL_STACK_PAGES);
		kfree(thread);
		return NULL;
	}

	uintptr_t kernel_stack_virt = PHYS_TO_VIRT(kernel_stack);
	if (!map_pages(NULL, kernel_stack_virt, kernel_stack,
				   PROCESS_KERNEL_STACK_PAGES * PAGE_SIZE,
				   VMM_PRESENT | VMM_WRITABLE | VMM_NX)) {
		pfree((void *)fpu_state_phys, 1);
		pfree((void *)kernel_stack, PROCESS_KERNEL_STACK_PAGES);
		kfree(thread);
		return NULL;
	}

	thread->tid = process_tid_alloc();
	thread->process = process;
	thread->state = THREAD_STATE_CREATED;
	thread->kernel_stack = kernel_stack_virt;
	thread->fpu_state_phys = fpu_state_phys;
	thread->fpu_state = (uint8_t *)PHYS_TO_VIRT(fpu_state_phys);
	memset(thread->fpu_state, 0, PAGE_SIZE);
	*(uint16_t *)(void *)thread->fpu_state = 0x037f;
	*(uint32_t *)(void *)(thread->fpu_state + 24) = 0x1f80;
	thread->user_stack = user_stack;
	thread->context.rax = argument;
	thread->context.rdi = argument;
	thread->context.rip = entry;
	thread->context.rsp = user_stack;
	thread->context.rflags = 0x202;
	thread->context.cr3 =
		(uint64_t)(uintptr_t)process->address_space->pagemap;
	if (user_stack) {
		thread->context.cs = 0x23;
		thread->context.ss = 0x1b;
	} else {
		thread->context.rip = (uintptr_t)thread_trampoline;
		thread->context.rsp =
			kernel_stack_virt + PROCESS_KERNEL_STACK_PAGES * PAGE_SIZE;
		thread->context.cs = 0x08;
		thread->context.ss = 0x10;
	}
	thread->weight = SCHEDULER_DEFAULT_WEIGHT;
	thread->time_slice_ns =
		SCHEDULER_BASE_SLICE_NS;
	thread->cpu = cpu_get_current_id();
	thread->cpu_affinity = UINT64_MAX;
	thread->user_thread = user_stack != 0;
	thread->context.cr3 =
		(uint64_t)(uintptr_t)process->address_space->pagemap;
	thread->context.kernel_rsp0 =
		kernel_stack_virt + PROCESS_KERNEL_STACK_PAGES * PAGE_SIZE;
	thread->context.kernel_rsp =
		thread->context.kernel_rsp0 - sizeof(uintptr_t);
	*(uintptr_t *)thread->context.kernel_rsp =
		(uintptr_t)thread_trampoline;
	thread->context.rbx = entry;
	thread->context.rbp = argument;
	thread->context.rflags = 0x202;
	thread->context.rip = entry;
	thread->context.fs_base = 0;
	thread->context.gs_base = 0;
	thread->context.fpu_state =
		(uint64_t)(uintptr_t)thread->fpu_state;
	thread->context.rip = entry;
	thread->context.rsp = user_stack;
	thread->context.rflags = 0x202;

	spinlock_acquire(&process->lock);
	thread->next = process->threads;
	process->threads = thread;
	process->thread_count++;
	if (!process->main_thread)
		process->main_thread = thread;
	spinlock_release(&process->lock);
	return thread;
}

void process_thread_enter_current(void)
{
	struct process_thread *thread =
		scheduler_current(cpu_get_current_id());
	if (!thread)
		return;
	if (thread->user_thread) {
		enter_usermode(thread->context.rip,
					   thread->context.rsp,
					   thread->context.cr3);
		return;
	}

	typedef uint64_t (*kernel_entry_t)(uintptr_t);
	kernel_entry_t entry =
		(kernel_entry_t)(uintptr_t)thread->context.rbx;
	uintptr_t argument =
		(uintptr_t)thread->context.rbp;
	uint64_t result = entry(argument);
	process_thread_exit_current((uint32_t)result);
}

struct process_thread *process_thread_create_with_stack(
	struct process *process, uintptr_t entry, uintptr_t user_stack,
	uintptr_t argument, uint32_t cpu)
{
	struct process_thread *thread =
		process_thread_create(process, entry, user_stack, argument);
	if (!thread)
		return NULL;
	thread->cpu = cpu;
	thread->cpu_affinity = 1ULL << cpu;
	return thread;
}

static uintptr_t stack_setup(struct address_space *address_space,
							 char *const argv[], char *const envp[])
{
	size_t argc = 0;
	size_t envc = 0;
	while (argv && argv[argc])
		argc++;
	while (envp && envp[envc])
		envc++;

	uintptr_t stack_base =
		PROCESS_USER_STACK_TOP -
		PROCESS_USER_STACK_PAGES * PAGE_SIZE;
	if (!vallocatv(address_space->vctx, stack_base,
				   PROCESS_USER_STACK_PAGES,
				   VALLOC_RW | VALLOC_USER))
		return 0;

	uintptr_t physical =
		vget_phys(address_space->pagemap, stack_base);
	if (!physical)
		return 0;

	uint8_t *stack =
		(uint8_t *)PHYS_TO_VIRT(physical);
	uintptr_t *argv_ptrs =
		(uintptr_t *)kmalloc((argc + 1) * sizeof(uintptr_t));
	uintptr_t *envp_ptrs =
		(uintptr_t *)kmalloc((envc + 1) * sizeof(uintptr_t));
	if ((!argv_ptrs && argc) || (!envp_ptrs && envc))
		goto failed;

	size_t offset = PROCESS_USER_STACK_PAGES * PAGE_SIZE;
	for (size_t i = 0; i < argc; i++) {
		size_t length = strlen(argv[i]) + 1;
		if (length > offset)
			goto failed;
		offset -= length;
		memcpy(stack + offset, argv[i], length);
		argv_ptrs[i] = stack_base + offset;
	}
	for (size_t i = 0; i < envc; i++) {
		size_t length = strlen(envp[i]) + 1;
		if (length > offset)
			goto failed;
		offset -= length;
		memcpy(stack + offset, envp[i], length);
		envp_ptrs[i] = stack_base + offset;
	}

	size_t argument_bytes =
		(argc + envc + 3) * sizeof(uintptr_t);
	if (argument_bytes > offset)
		goto failed;
	offset = ALIGN_DOWN(offset - argument_bytes, 16);

	uintptr_t *arguments = (uintptr_t *)(stack + offset);
	size_t index = 0;
	arguments[index++] = argc;
	for (size_t i = 0; i < argc; i++)
		arguments[index++] = argv_ptrs[i];
	arguments[index++] = 0;
	for (size_t i = 0; i < envc; i++)
		arguments[index++] = envp_ptrs[i];
	arguments[index++] = 0;

	kfree(argv_ptrs);
	kfree(envp_ptrs);
	return stack_base + offset;

failed:
	kfree(argv_ptrs);
	kfree(envp_ptrs);
	vfree_range(address_space->vctx, stack_base,
				PROCESS_USER_STACK_PAGES);
	return 0;
}

static struct process *process_alloc_process(struct process *parent,
											 const char *name)
{
	struct process *process = process_alloc(parent, name);
	if (!process)
		return NULL;

	process->address_space = address_space_create();
	process->signals = signal_state_create();
	if (!process->address_space || !process->signals) {
		address_space_release(process->address_space);
		signal_state_release(process->signals);
		kfree(process);
		return NULL;
	}
	process->state = PROCESS_STATE_CREATED;
	return process;
}

void process_manager_init(void)
{
	if (process_manager_initialized)
		return;

	spinlock_init(&process_manager_lock);
	init_process = process_alloc(NULL, "kernel");
	if (!init_process)
		kpanicf(NULL, "process: failed to create kernel process");

	init_process->address_space = address_space_create_kernel();
	init_process->signals = signal_state_create();
	if (!init_process->address_space || !init_process->signals)
		kpanicf(NULL, "process: failed to initialize kernel process");

	init_process->state = PROCESS_STATE_RUNNING;
	init_process->uid = 0;
	init_process->gid = 0;
	init_process->euid = 0;
	init_process->egid = 0;
	init_process->suid = 0;
	init_process->sgid = 0;

	spinlock_acquire(&process_manager_lock);
	process_add_locked(init_process);
	spinlock_release(&process_manager_lock);
	for (size_t cpu = 0; cpu < CONFIG_CPU_MAX_COUNT; cpu++)
		current_process[cpu] = init_process;
	process_manager_initialized = true;
}

struct process *process_manager_init_process(void)
{
	return init_process;
}

struct process *process_create_elf(struct process *parent, const void *image,
								   size_t size, char *const argv[],
								   char *const envp[])
{
	if (!process_manager_initialized || !image)
		return NULL;
	if (!parent)
		parent = init_process;

	struct process *process =
		process_alloc_process(parent, "elf-process");
	if (!process)
		return NULL;

	uint64_t entry;
	if (!elf64_load(image, size, process->address_space->pagemap,
					&entry))
		goto failed;

	uintptr_t stack = stack_setup(process->address_space, argv, envp);
	if (!stack)
		goto failed;

	if (!process_thread_create(process, entry, stack, 0))
		goto failed;

	process->state = PROCESS_STATE_RUNNING;
	process->threads->state = THREAD_STATE_RUNNING;

	spinlock_acquire(&process_manager_lock);
	process_add_locked(process);
	spinlock_release(&process_manager_lock);
	process_add_child(parent, process);
	return process;

failed:
	process_free(process);
	return NULL;
}

struct process *process_create_kernel_thread(struct process *parent,
											 const char *name,
											 uintptr_t entry,
											 uintptr_t argument)
{
	if (!process_manager_initialized)
		return NULL;
	if (!parent)
		parent = init_process;
	if (!entry)
		return NULL;

	struct process *process = process_alloc(parent, name);
	if (!process)
		return NULL;

	process->address_space = address_space_create_kernel();
	process->signals = signal_state_create();
	if (!process->address_space || !process->signals)
		goto failed;

	struct process_thread *thread =
		process_thread_create(process, entry, 0, argument);
	if (!thread)
		goto failed;

	thread->context.rip = entry;
	thread->context.rdi = argument;
	thread->context.rsp = 0;
	thread->context.cr3 = (uint64_t)(uintptr_t)kernel_pm;
	thread->context.cs = 0x08;
	thread->context.ss = 0x10;
	thread->state = THREAD_STATE_READY;
	process->state = PROCESS_STATE_RUNNING;
	process->main_thread = thread;

	spinlock_acquire(&process_manager_lock);
	process_add_locked(process);
	spinlock_release(&process_manager_lock);
	process_add_child(parent, process);
	return process;

failed:
	address_space_release(process->address_space);
	signal_state_release(process->signals);
	kfree(process);
	return NULL;
}

struct process *process_exec(struct process *process, const void *image,
							 size_t size, char *const argv[],
							 char *const envp[])
{
	if (!process || !image)
		return NULL;

	spinlock_acquire(&process->lock);
	if (process->thread_count != 1 ||
		process->state == PROCESS_STATE_ZOMBIE) {
		spinlock_release(&process->lock);
		return NULL;
	}
	spinlock_release(&process->lock);

	struct address_space *address_space = address_space_create();
	if (!address_space)
		return NULL;

	uint64_t entry;
	if (!elf64_load(image, size, address_space->pagemap, &entry))
		goto failed_address;

	uintptr_t stack = stack_setup(address_space, argv, envp);
	if (!stack)
		goto failed_address;

	spinlock_acquire(&process->lock);
	struct process_thread *thread = process->main_thread;
	struct address_space *old_address_space = process->address_space;
	process->address_space = address_space;
	thread->context.rax = 0;
	thread->context.rdi = 0;
	thread->context.rip = entry;
	thread->context.rsp = stack;
	thread->context.rflags = 0x202;
	thread->context.cr3 =
		(uint64_t)(uintptr_t)address_space->pagemap;
	thread->context.cs = 0x23;
	thread->context.ss = 0x1b;
	thread->user_stack = stack;
	thread->state = THREAD_STATE_RUNNING;
	process->state = PROCESS_STATE_RUNNING;
	spinlock_release(&process->lock);

	address_space_release(old_address_space);
	return process;

failed_address:
	address_space_release(address_space);
	return NULL;
}

struct process *process_clone(struct process *parent, uint32_t flags,
							  uintptr_t entry, uintptr_t stack,
							  uintptr_t argument)
{
	if (!parent)
		return NULL;
	if (!process_manager_initialized)
		return NULL;

	struct process *process =
		process_alloc(parent, parent->name);
	if (!process)
		return NULL;

	if (flags & CLONE_VM) {
		process->address_space = parent->address_space;
		address_space_acquire(process->address_space);
	} else {
		process->address_space = address_space_copy(parent->address_space);
	}

	if (flags & CLONE_SIGHAND) {
		process->signals = parent->signals;
		signal_state_acquire(process->signals);
	} else {
		process->signals = signal_state_copy(parent->signals);
	}

	if (!process->address_space || !process->signals)
		goto failed;

	if (flags & CLONE_THREAD)
		process->tgid = parent->tgid;
	else
		process->tgid = process->pid;

	struct process_thread *parent_thread = parent->main_thread;
	if (!parent_thread)
		goto failed;

	uintptr_t thread_entry = entry;
	uintptr_t thread_stack = stack;
	if (!thread_entry)
		thread_entry = parent_thread->context.rip;
	if (!thread_stack)
		thread_stack = parent_thread->context.rsp;

	struct process_thread *thread =
		process_thread_create(process, thread_entry, thread_stack, argument);
	if (!thread)
		goto failed;

	memcpy(&thread->context, &parent_thread->context,
		   sizeof(thread->context));
	thread->context.rip = thread_entry;
	thread->context.rsp = thread_stack;
	thread->context.rax = (flags & CLONE_THREAD) ? argument : 0;
	thread->context.rdi = argument;
	thread->context.cr3 =
		(uint64_t)(uintptr_t)process->address_space->pagemap;
	thread->context.cs = 0x23;
	thread->context.ss = 0x1b;
	thread->state = THREAD_STATE_RUNNING;
	process->state = PROCESS_STATE_RUNNING;

	spinlock_acquire(&process_manager_lock);
	process_add_locked(process);
	spinlock_release(&process_manager_lock);
	process_add_child(parent, process);
	return process;

failed:
	address_space_release(process->address_space);
	signal_state_release(process->signals);
	kfree(process);
	return NULL;
}

void process_exit(struct process *process, uint32_t status)
{
	if (!process)
		return;

	spinlock_acquire(&process->lock);
	process->exit_code = status;
	process->state = PROCESS_STATE_ZOMBIE;
	spinlock_release(&process->lock);

	process_reparent_children(process);

	for (struct process_thread *thread = process->threads;
		 thread; thread = thread->next) {
		if (!scheduler_thread_remove(thread))
			error("process: failed to remove exited thread %u\n",
				  thread->tid);
	}
}

bool process_reap(struct process *process)
{
	if (!process)
		return false;

	for (struct process_thread *thread = process->threads;
		 thread; thread = thread->next) {
		if (scheduler_thread_is_current(thread) &&
			scheduler_current(cpu_get_current_id()) == thread)
			return false;
		while (!scheduler_thread_is_detached(thread))
			cpu_nop();
	}

	spinlock_acquire(&process_manager_lock);
	spinlock_acquire(&process->lock);
	if (process->reaped) {
		spinlock_release(&process->lock);
		spinlock_release(&process_manager_lock);
		return false;
	}

	process->reaped = true;
	process->state = PROCESS_STATE_DEAD;
	struct process **link = &process_list;
	while (*link && *link != process)
		link = &(*link)->next;
	if (*link)
		*link = process->next;
	process->next = NULL;
	spinlock_release(&process->lock);
	spinlock_release(&process_manager_lock);

	process_remove_child(process);
	process_release(process);
	return true;
}

pid_t process_wait(struct process *parent, pid_t pid, uint32_t *status,
				   uint32_t options)
{
	if (!parent)
		return -ECHILD;

	struct process *child = NULL;
	spinlock_acquire(&parent->lock);
	for (struct process *candidate = parent->children;
		 candidate; candidate = candidate->next_sibling) {
		if ((pid == -1 || candidate->pid == pid) &&
			candidate->state == PROCESS_STATE_ZOMBIE) {
			child = candidate;
			break;
		}
	}
	spinlock_release(&parent->lock);

	if (!child) {
		if (options & PROCESS_WNOHANG)
			return 0;
		return -EAGAIN;
	}

	process_acquire(child->pid);
	if (status)
		*status = child->exit_code;
	pid_t child_pid = child->pid;
	process_reap(child);
	process_release(child);
	return child_pid;
}

struct process *process_acquire(pid_t pid)
{
	spinlock_acquire(&process_manager_lock);
	for (struct process *process = process_list;
		 process; process = process->next) {
		if (process->pid == pid && !process->reaped) {
			process->refcount++;
			spinlock_release(&process_manager_lock);
			return process;
		}
	}
	spinlock_release(&process_manager_lock);
	return NULL;
}

void process_release(struct process *process)
{
	if (!process)
		return;

	spinlock_acquire(&process_manager_lock);
	if (process->refcount == 0) {
		spinlock_release(&process_manager_lock);
		return;
	}
	process->refcount--;
	bool destroy = process->refcount == 0 && process->reaped;
	spinlock_release(&process_manager_lock);
	if (destroy)
		process_free(process);
}

struct process *process_find(pid_t pid)
{
	return process_acquire(pid);
}

struct process *process_current(void)
{
	uint32_t cpu = cpu_get_current_id();
	if (cpu >= CONFIG_CPU_MAX_COUNT)
		return init_process;
	return current_process[cpu];
}

void process_set_current(struct process *process)
{
	uint32_t cpu = cpu_get_current_id();
	if (cpu < CONFIG_CPU_MAX_COUNT)
		current_process[cpu] = process;
}

void process_thread_exit(struct process_thread *thread, uint32_t status)
{
	if (!thread)
		return;
	struct process *process = thread->process;
	if (!scheduler_thread_remove(thread))
		return;
	spinlock_acquire(&process->lock);
	thread->exit_code = status;
	bool all_exited = true;
	for (struct process_thread *candidate = process->threads;
		 candidate; candidate = candidate->next) {
		if (candidate->state != THREAD_STATE_EXITED) {
			all_exited = false;
			break;
		}
	}
	spinlock_release(&process->lock);
	if (all_exited)
		process_exit(process, status);
}

void process_thread_exit_current(uint32_t status)
{
	struct process_thread *thread = scheduler_current(cpu_get_current_id());
	if (!thread)
		return;
	if (thread->process && thread->process->state == PROCESS_STATE_ZOMBIE)
		return;
	thread->in_syscall = false;
	thread->needs_reschedule = true;
	process_thread_exit(thread, status);
	scheduler_schedule();
}

bool process_signal_send(struct process *process, int signal)
{
	if (!process || signal <= 0 || signal >= PROCESS_SIGNAL_COUNT)
		return false;
	struct signal_state *state = process->signals;
	if (!state)
		return false;
	spinlock_acquire(&state->lock);
	state->pending |= 1ULL << (signal - 1);
	spinlock_release(&state->lock);
	return true;
}

bool process_signal_clear(struct process *process, int signal)
{
	if (!process || signal <= 0 || signal >= PROCESS_SIGNAL_COUNT)
		return false;
	struct signal_state *state = process->signals;
	if (!state)
		return false;
	spinlock_acquire(&state->lock);
	state->pending &= ~(1ULL << (signal - 1));
	spinlock_release(&state->lock);
	return true;
}

bool process_signal_pending(struct process *process, int signal)
{
	if (!process || signal <= 0 || signal >= PROCESS_SIGNAL_COUNT)
		return false;
	struct signal_state *state = process->signals;
	if (!state)
		return false;
	spinlock_acquire(&state->lock);
	bool pending =
		(state->pending & (1ULL << (signal - 1))) != 0;
	spinlock_release(&state->lock);
	return pending;
}

void process_set_name(struct process *process, const char *name)
{
	if (!process || !name)
		return;
	spinlock_acquire(&process->lock);
	memset(process->name, 0, sizeof(process->name));
	strncpy(process->name, name, sizeof(process->name) - 1);
	spinlock_release(&process->lock);
}
