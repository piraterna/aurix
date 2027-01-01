/*********************************************************************************/
/* Module Name:  scheduler_test.c */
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

#include <config.h>

#ifdef CONFIG_COMPILE_TESTS

#include <arch/cpu/cpu.h>
#include <time/time.h>
#include <debug/log.h>
#include <lib/string.h>
#include <sys/elf.h>
#include <sys/process.h>
#include <sys/scheduler.h>
#include <test/test.h>
#include <debug/uart.h>

static void test_kernel_thread(void)
{
	for (;;) {
		scheduler_block_current(UINT64_MAX);
	}
}

static uint8_t userspace_test_elf[16384];

static void userspace_test_image(void)
{
	elf64_header_t *header = (elf64_header_t *)userspace_test_elf;
	elf64_program_header_t *program =
		(elf64_program_header_t *)(userspace_test_elf + 64);
	memset(userspace_test_elf, 0, sizeof(userspace_test_elf));

	header->ident[0] = ELF_MAGIC0;
	header->ident[1] = ELF_MAGIC1;
	header->ident[2] = ELF_MAGIC2;
	header->ident[3] = ELF_MAGIC3;
	header->ident[4] = ELF_CLASS64;
	header->ident[5] = ELF_DATA_LSB;
	header->ident[6] = 1;
	header->type = ELF_TYPE_EXEC;
	header->machine = ELF_MACHINE_X86_64;
	header->version = 1;
	header->entry = 0x400000;
	header->phoff = 64;
	header->ehsize = sizeof(*header);
	header->phentsize = sizeof(*program);
	header->phnum = 2;

	program[0].type = ELF_PROGRAM_LOAD;
	program[0].flags = ELF_FLAG_READ | ELF_FLAG_EXEC;
	program[0].offset = 4096;
	program[0].vaddr = 0x400000;
	program[0].filesz = 50;
	program[0].memsz = 4096;
	program[0].align = 4096;

	program[1].type = ELF_PROGRAM_LOAD;
	program[1].flags = ELF_FLAG_READ;
	program[1].offset = 8192;
	program[1].vaddr = 0x401000;
	program[1].filesz = 16;
	program[1].memsz = 4096;
	program[1].align = 4096;

	uint8_t code[] = {
		0x48,0xc7,0xc0,0x03,0x00,0x00,0x00,
		0x48,0xc7,0xc7,0x01,0x00,0x00,0x00,
		0x48,0xbe,0x00,0x10,0x40,0x00,0x00,0x00,0x00,0x00,
		0x48,0xc7,0xc2,0x10,0x00,0x00,0x00,
		0x0f,0x05,
		0x48,0xc7,0xc0,0x00,0x00,0x00,0x00,
		0x48,0xc7,0xc7,0x00,0x00,0x00,0x00,
		0x0f,0x05
	};
	memcpy(userspace_test_elf + 4096, code, sizeof(code));
	memcpy(userspace_test_elf + 8192, "Aurix userspace\n", 16);
}

static void scheduler_manager_test(void)
{
	struct process *init = process_manager_init_process();
	TEST_ASSERT(init != NULL);

	struct process *thread_a =
		process_create_kernel_thread(init, "sched-test-a",
									  (uintptr_t)test_kernel_thread, 1);
	struct process *thread_b =
		process_create_kernel_thread(init, "sched-test-b",
									  (uintptr_t)test_kernel_thread, 2);
	struct process *thread_c =
		process_create_kernel_thread(init, "sched-test-c",
									  (uintptr_t)test_kernel_thread, 3);
	TEST_ASSERT(thread_a != NULL);
	TEST_ASSERT(thread_b != NULL);
	TEST_ASSERT(thread_c != NULL);

	struct process_thread *task_a = thread_a->main_thread;
	struct process_thread *task_b = thread_b->main_thread;
	struct process_thread *task_c = thread_c->main_thread;

	task_a->cpu = 0;
	task_b->cpu = 0;
	task_c->cpu = scheduler_cpu_count() > 1 ? 1 : 0;
	task_a->weight = 2048;
	task_b->weight = 512;
	task_c->weight = 1024;
	TEST_ASSERT(scheduler_set_affinity(task_a, 1));
	TEST_ASSERT(scheduler_set_affinity(task_b, 1));
	TEST_ASSERT(scheduler_set_affinity(task_c,
									   scheduler_cpu_count() > 1 ? 2 : 1));

	TEST_ASSERT(scheduler_thread_add(task_a));
	TEST_ASSERT(scheduler_thread_add(task_b));
	TEST_ASSERT(scheduler_thread_add(task_c));

	TEST_ASSERT(scheduler_thread_sleep(task_b, 0));
	TEST_ASSERT(scheduler_thread_wake(task_b));
	TEST_ASSERT(scheduler_thread_yield(task_a));

	scheduler_debug_thread(task_a, task_a->cpu);
	scheduler_debug_thread(task_b, task_b->cpu);
	scheduler_debug_thread(task_c, task_c->cpu);

	if (scheduler_cpu_count() == 0)
		TEST_ASSERT(false);

	struct process_thread *selected = scheduler_peek_next(0);
	TEST_ASSERT(selected != NULL);
	scheduler_debug_thread(selected, 0);
	info("sched-test: selected process=%u thread=%u on cpu0\n",
		 selected->process->pid, selected->tid);

	if (scheduler_cpu_count() > 1 && task_c->cpu == 1 &&
		task_c->on_rq) {
		struct process_thread *selected_cpu1 = scheduler_peek_next(1);
		if (selected_cpu1) {
			scheduler_debug_thread(selected_cpu1, 1);
			info("sched-test: selected process=%u thread=%u on cpu1\n",
				 selected_cpu1->process->pid, selected_cpu1->tid);
		} else {
			info("sched-test: cpu1 idle\n");
		}
	} else if (scheduler_cpu_count() > 1) {
		info("sched-test: cpu1 idle\n");
	}

	scheduler_thread_remove(task_a);
	scheduler_thread_remove(task_b);
	scheduler_thread_remove(task_c);

	process_exit(thread_a, 0);
	process_exit(thread_b, 0);
	process_exit(thread_c, 0);
}

static void scheduler_stress_test_runner(void)
{
	struct scheduler_stress_stats stats =
		scheduler_stress_test(2000);
	TEST_ASSERT(stats.failures == 0);
	TEST_ASSERT(stats.iterations == 2000);
	TEST_ASSERT(stats.enqueues >= scheduler_cpu_count());
	TEST_ASSERT(stats.sleeps > 0);
	TEST_ASSERT(stats.wakes > 0);
	info("sched-stress: iterations=%llu enqueues=%llu dequeues=%llu "
		 "sleeps=%llu wakes=%llu balances=%llu preemptions=%llu "
		 "failures=%llu\n",
		 (unsigned long long)stats.iterations,
		 (unsigned long long)stats.enqueues,
		 (unsigned long long)stats.dequeues,
		 (unsigned long long)stats.sleeps,
		 (unsigned long long)stats.wakes,
		 (unsigned long long)stats.balances,
		 (unsigned long long)stats.preemptions,
		 (unsigned long long)stats.failures);
}

static void scheduler_preemption_stress_test(void)
{
	uint64_t start = get_ms();
	struct scheduler_stats before = scheduler_get_stats();
	for (uint32_t i = 0; i < 1000; i++) {
		scheduler_tick(get_ms() * 1000000ULL);
		scheduler_reschedule_request();
	}
	struct scheduler_stats after = scheduler_get_stats();
	TEST_ASSERT(after.preempt_count >= before.preempt_count);
	TEST_ASSERT(get_ms() >= start);
	info("sched-preempt-stress: ticks=1000 elapsed=%llu ms "
		 "preempts=%llu schedules=%llu\n",
		 (unsigned long long)(get_ms() - start),
		 (unsigned long long)(after.preempt_count -
							  before.preempt_count),
		 (unsigned long long)(after.schedule_count -
							  before.schedule_count));
}

static void scheduler_affinity_migration_test(void)
{
	if (scheduler_cpu_count() < 2)
		return;

	struct process *init = process_manager_init_process();
	TEST_ASSERT(init != NULL);
	struct process *process =
		process_create_kernel_thread(init, "sched-migrate",
									  (uintptr_t)test_kernel_thread, 43);
	TEST_ASSERT(process != NULL);
	struct process_thread *thread = process->main_thread;
	TEST_ASSERT(thread != NULL);
	TEST_ASSERT(scheduler_set_affinity(thread, UINT64_C(1)));
	TEST_ASSERT(scheduler_thread_add(thread));
	TEST_ASSERT(thread->cpu == 0);
	TEST_ASSERT(scheduler_set_affinity(thread, UINT64_C(2)));
	TEST_ASSERT(thread->cpu == 1);
	TEST_ASSERT(thread->on_rq ||
				scheduler_current(1) == thread);
	TEST_ASSERT(scheduler_cpu_affinity(thread) == UINT64_C(2));
	TEST_ASSERT(scheduler_thread_remove(thread));
	process_exit(process, 0);
	TEST_ASSERT(scheduler_validate_invariants());
}

static void scheduler_timed_sleep_test(void)
{
	struct process *init = process_manager_init_process();
	TEST_ASSERT(init != NULL);
	struct process *early_process =
		process_create_kernel_thread(init, "sched-sleep-early",
									  (uintptr_t)test_kernel_thread, 44);
	struct process *late_process =
		process_create_kernel_thread(init, "sched-sleep-late",
									  (uintptr_t)test_kernel_thread, 45);
	TEST_ASSERT(early_process != NULL);
	TEST_ASSERT(late_process != NULL);

	struct process_thread *early = early_process->main_thread;
	struct process_thread *late = late_process->main_thread;
	uint64_t now = get_ns();
	uint64_t early_deadline = now + 10000000ULL;
	uint64_t late_deadline = now + 20000000ULL;
	TEST_ASSERT(scheduler_set_affinity(early, UINT64_C(1)));
	TEST_ASSERT(scheduler_set_affinity(late, UINT64_C(1)));
	TEST_ASSERT(scheduler_thread_add(early));
	TEST_ASSERT(scheduler_thread_add(late));
	TEST_ASSERT(scheduler_thread_sleep(early, early_deadline));
	TEST_ASSERT(scheduler_thread_sleep(late, late_deadline));

	scheduler_tick(early_deadline);
	TEST_ASSERT(early->state == THREAD_STATE_READY);
	TEST_ASSERT(early->on_rq);
	TEST_ASSERT(late->state == THREAD_STATE_SLEEPING);
	TEST_ASSERT(!late->on_rq);

	scheduler_tick(late_deadline);
	TEST_ASSERT(late->state == THREAD_STATE_READY);
	TEST_ASSERT(late->on_rq);
	TEST_ASSERT(scheduler_thread_remove(early));
	TEST_ASSERT(scheduler_thread_remove(late));
	process_exit(early_process, 0);
	process_exit(late_process, 0);
	TEST_ASSERT(scheduler_validate_invariants());
}

static void scheduler_balance_test(void)
{
	uint32_t cpu_count = scheduler_cpu_count();
	if (cpu_count < 2)
		return;

	struct process *init = process_manager_init_process();
	TEST_ASSERT(init != NULL);
	struct process *processes[4] = { 0 };
	uint64_t all_cpus =
		cpu_count >= 64
			? UINT64_MAX
			: (UINT64_C(1) << cpu_count) - 1;
	bool migrated = false;

	for (size_t i = 0; i < 4; i++) {
		processes[i] =
			process_create_kernel_thread(init, "sched-balance",
										 (uintptr_t)test_kernel_thread, i);
		TEST_ASSERT(processes[i] != NULL);
		struct process_thread *thread = processes[i]->main_thread;
		TEST_ASSERT(scheduler_set_affinity(thread, UINT64_C(1)));
		TEST_ASSERT(scheduler_thread_add(thread));
		TEST_ASSERT(scheduler_set_affinity(thread, all_cpus));
	}

	for (uint32_t i = 0; i < 4; i++)
		scheduler_balance();
	for (size_t i = 0; i < 4; i++)
		migrated |= processes[i]->main_thread->cpu != 0;
	TEST_ASSERT(migrated);

	for (size_t i = 0; i < 4; i++) {
		TEST_ASSERT(scheduler_thread_remove(processes[i]->main_thread));
		process_exit(processes[i], 0);
	}
	TEST_ASSERT(scheduler_validate_invariants());
}

static void scheduler_invariant_test(void)
{
	struct scheduler_invariants before =
		scheduler_get_invariants();
	TEST_ASSERT(scheduler_validate_invariants());
	TEST_ASSERT(before.affinity_violations == 0);
	TEST_ASSERT(before.invalid_current_entries == 0);
	TEST_ASSERT(before.duplicate_runnable_entries == 0);
	scheduler_debug_invariants();

	struct process *init = process_manager_init_process();
	TEST_ASSERT(init != NULL);
	struct process *process =
		process_create_kernel_thread(init, "sched-context",
									  (uintptr_t)test_kernel_thread, 42);
	TEST_ASSERT(process != NULL);
	struct process_thread *thread = process->main_thread;
	TEST_ASSERT(thread != NULL);
	TEST_ASSERT(thread->context.kernel_rsp0 ==
				thread->kernel_stack +
				PROCESS_KERNEL_STACK_PAGES * PAGE_SIZE);
	TEST_ASSERT(thread->fpu_state != NULL);
	TEST_ASSERT(((uintptr_t)thread->fpu_state & 63U) == 0);
	TEST_ASSERT(thread->context.fpu_state ==
				(uint64_t)(uintptr_t)thread->fpu_state);
	TEST_ASSERT(thread->context.kernel_rsp0 != 0);
	TEST_ASSERT(scheduler_thread_add(thread));
	TEST_ASSERT(scheduler_thread_sleep(thread, get_ns() + 2000000000ULL));
	TEST_ASSERT(thread->sleep_deadline != 0);
	process_exit(process, 0);
	TEST_ASSERT(thread->state == THREAD_STATE_EXITED);
	TEST_ASSERT(!thread->on_rq);
	TEST_ASSERT(thread->sleep_deadline == 0);
	TEST_ASSERT(scheduler_validate_invariants());
	info("sched-invariants: runnable=%llu running=%llu blocked=%llu "
		 "sleeping=%llu rq_entries=%llu sleep_entries=%llu\n",
		 (unsigned long long)before.runnable,
		 (unsigned long long)before.running,
		 (unsigned long long)before.blocked,
		 (unsigned long long)before.sleeping,
		 (unsigned long long)before.runqueue_entries,
		 (unsigned long long)before.sleep_queue_entries);
}

void scheduler_tests_run(void)
{
	test_run("scheduler run queues", scheduler_manager_test);
	test_run("scheduler stress", scheduler_stress_test_runner);
	test_run("scheduler preemption stress", scheduler_preemption_stress_test);
	test_run("scheduler affinity migration", scheduler_affinity_migration_test);
	test_run("scheduler timed sleep", scheduler_timed_sleep_test);
	test_run("scheduler load balancing", scheduler_balance_test);
	test_run("scheduler invariants", scheduler_invariant_test);
}

void scheduler_userspace_test(void)
{
	userspace_test_image();
	struct process *init = process_manager_init_process();
	struct process *process =
		process_create_elf(init, userspace_test_elf,
						   sizeof(userspace_test_elf), NULL, NULL);
	TEST_ASSERT(process != NULL);
	TEST_ASSERT(process->main_thread != NULL);
	TEST_ASSERT(process->main_thread->user_thread);
	TEST_ASSERT(scheduler_thread_add(process->main_thread));
	info("sched-test: entering ring 3 process=%u thread=%u\n",
		 process->pid, process->main_thread->tid);
	scheduler_schedule();
}

#endif
