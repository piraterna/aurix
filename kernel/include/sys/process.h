/*********************************************************************************/
/* Module Name:  process.h */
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

#ifndef _SYS_PROCESS_H
#define _SYS_PROCESS_H

#include <aurix/sys/spinlock.h>
#include <mm/vmm.h>
#include <sys/types.h>
#include <arch/cpu/switch.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PROCESS_NAME_MAX 64
#define PROCESS_USER_STACK_PAGES 16
#define PROCESS_USER_STACK_TOP 0x00007ffffff000ULL
#define PROCESS_KERNEL_STACK_PAGES 4

#define CLONE_VM          (1U << 0)
#define CLONE_FS          (1U << 1)
#define CLONE_FILES       (1U << 2)
#define CLONE_SIGHAND     (1U << 3)
#define CLONE_THREAD      (1U << 4)
#define CLONE_PARENT      (1U << 5)
#define CLONE_SETTLS      (1U << 6)

#define PROCESS_WNOHANG   (1U << 0)
#define PROCESS_WUNTRACED (1U << 1)
#define PROCESS_WCONTINUED (1U << 2)

#define PROCESS_SIGNAL_COUNT 64
#define PROCESS_RLIMIT_COUNT 16

typedef enum process_state {
	PROCESS_STATE_CREATED,
	PROCESS_STATE_RUNNING,
	PROCESS_STATE_SLEEPING,
	PROCESS_STATE_STOPPED,
	PROCESS_STATE_ZOMBIE,
	PROCESS_STATE_DEAD
} process_state_t;

typedef enum thread_state {
	THREAD_STATE_CREATED,
	THREAD_STATE_RUNNING,
	THREAD_STATE_READY,
	THREAD_STATE_BLOCKED,
	THREAD_STATE_SLEEPING,
	THREAD_STATE_STOPPED,
	THREAD_STATE_EXITED
} thread_state_t;

struct address_space {
	pagetable *pagemap;
	vctx_t *vctx;
	uint32_t refcount;
	spinlock_t lock;
	uint8_t *fpu_state;
	uintptr_t fpu_state_phys;
};

struct signal_action {
	uintptr_t handler;
	uint64_t mask;
	uint32_t flags;
};

struct signal_state {
	uint64_t pending;
	uint64_t blocked;
	struct signal_action actions[PROCESS_SIGNAL_COUNT];
	uint32_t refcount;
	spinlock_t lock;
};

struct process_limits {
	uint64_t soft;
	uint64_t hard;
};

struct thread_context {
	uint64_t rax;
	uint64_t rbx;
	uint64_t rcx;
	uint64_t rdx;
	uint64_t rbp;
	uint64_t rdi;
	uint64_t rsi;
	uint64_t r8;
	uint64_t r9;
	uint64_t r10;
	uint64_t r11;
	uint64_t r12;
	uint64_t r13;
	uint64_t r14;
	uint64_t r15;
	uint64_t rip;
	uint64_t rsp;
	uint64_t rflags;
	uint64_t cr3;
	uint64_t fs_base;
	uint64_t gs_base;
	uint16_t cs;
	uint16_t ss;
	uint64_t kernel_rsp;
	uint64_t kernel_rsp0;
	uint64_t fpu_state;
};

struct process;
struct process_thread;

struct process_thread {
	pid_t tid;
	struct process *process;
	thread_state_t state;
	uint32_t exit_code;
	uint64_t kernel_stack;
	uint64_t user_stack;
	struct thread_context context;
	uint64_t pending_signals;
	uint64_t blocked_signals;
	uint64_t vruntime;
	uint64_t deadline;
	int64_t lag;
	uint32_t weight;
	uint64_t time_slice_ns;
	uint64_t run_start_ns;
	uint64_t slice_deadline_ns;
	uint64_t wakeup_ns;
	uint32_t cpu;
	bool runnable;
	bool on_rq;
	bool idle;
	uint64_t cpu_affinity;
	struct process_thread *next;
	bool user_thread;
	bool in_syscall;
	bool needs_reschedule;
	struct process_thread *sleep_prev;
	struct process_thread *sleep_next;
	uint64_t sleep_deadline;
	uint8_t *fpu_state;
	uintptr_t fpu_state_phys;
};

struct process {
	pid_t pid;
	pid_t tgid;
	pid_t ppid;
	pid_t pgid;
	pid_t sid;
	uid_t uid;
	gid_t gid;
	uid_t euid;
	gid_t egid;
	uid_t suid;
	gid_t sgid;
	mode_t umask;

	char name[PROCESS_NAME_MAX];
	process_state_t state;
	uint32_t exit_code;
	bool reaped;
	uint32_t refcount;

	struct address_space *address_space;
	struct signal_state *signals;
	struct process_limits limits[PROCESS_RLIMIT_COUNT];

	struct process *parent;
	struct process *next_sibling;
	struct process *prev_sibling;
	struct process *children;
	struct process *next;

	struct process_thread *threads;
	size_t thread_count;
	struct process_thread *main_thread;

	spinlock_t lock;
};

void process_manager_init(void);
struct process *process_manager_init_process(void);

struct process *process_create_elf(struct process *parent, const void *image,
								   size_t size, char *const argv[],
								   char *const envp[]);
struct process *process_create_kernel_thread(struct process *parent,
											 const char *name,
											 uintptr_t entry,
											 uintptr_t argument);
struct process *process_clone(struct process *parent, uint32_t flags,
							  uintptr_t entry, uintptr_t stack,
							  uintptr_t argument);
struct process *process_exec(struct process *process, const void *image,
							 size_t size, char *const argv[],
							 char *const envp[]);

void process_exit(struct process *process, uint32_t status);
pid_t process_wait(struct process *parent, pid_t pid, uint32_t *status,
				   uint32_t options);
bool process_reap(struct process *process);

struct process *process_acquire(pid_t pid);
void process_release(struct process *process);
struct process *process_find(pid_t pid);
struct process *process_current(void);
void process_set_current(struct process *process);

struct process_thread *process_thread_create(struct process *process,
											 uintptr_t entry,
											 uintptr_t user_stack,
											 uintptr_t argument);
struct process_thread *process_thread_create_with_stack(
	struct process *process, uintptr_t entry, uintptr_t user_stack,
	uintptr_t argument, uint32_t cpu);
void process_thread_exit(struct process_thread *thread, uint32_t status);
void process_thread_exit_current(uint32_t status);

bool process_signal_send(struct process *process, int signal);
bool process_signal_clear(struct process *process, int signal);
bool process_signal_pending(struct process *process, int signal);
void process_set_name(struct process *process, const char *name);

#endif /* _SYS_PROCESS_H */
