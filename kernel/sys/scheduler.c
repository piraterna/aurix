/*********************************************************************************/
/* Module Name:  scheduler.c */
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
#include <arch/cpu/gdt.h>
#include <arch/sys/irqlock.h>
#include <arch/apic/apic.h>
#include <acpi/madt.h>
#include <config.h>
#include <sys/scheduler.h>
#include <time/time.h>
#include <debug/log.h>
#include <arch/cpu/cpu.h>

#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <stdint.h>

#define SCHEDULER_RUNQUEUE_CAPACITY 1024

struct scheduler_runqueue {
	irqlock_t lock;
	volatile uint32_t lock_owner;
	struct process_thread *heap[SCHEDULER_RUNQUEUE_CAPACITY];
	size_t count;
	struct process_thread *current;
	bool preempt_pending;
	uint64_t minimum_vruntime;
	uint64_t average_vruntime;
};

static uint64_t scheduler_lock_deadline(void)
{
	return get_ns() + 500000000ULL;
}

static bool scheduler_runqueue_lock(struct scheduler_runqueue *runqueue)
{
	uint64_t deadline = scheduler_lock_deadline();
	while (!irqlock_try_acquire(&runqueue->lock)) {
		if (get_ns() >= deadline)
			return false;
		__asm__ volatile("pause");
	}
	return true;
}

static bool scheduler_runqueue_unlock(struct scheduler_runqueue *runqueue)
{
	if (!irqlock_held(&runqueue->lock))
		return false;
	irqlock_release(&runqueue->lock);
	return true;
}

static struct scheduler_runqueue runqueues[CONFIG_CPU_MAX_COUNT];
static struct process_thread *idle_threads[CONFIG_CPU_MAX_COUNT];
static struct process_thread *sleep_queue;
static spinlock_t sleep_queue_lock;
static irqlock_t transition_lock;
static struct scheduler_stats scheduler_stats;
static bool scheduler_initialized;
static bool preemption_enabled[CONFIG_CPU_MAX_COUNT];
static uint64_t last_balance_ns[CONFIG_CPU_MAX_COUNT];

static bool scheduler_thread_add_internal(struct process_thread *thread,
										 uint32_t target_cpu);
static void scheduler_timer_update(void);
static uint64_t scheduler_average_vruntime(
	struct scheduler_runqueue *runqueue);
static int64_t scheduler_compute_lag(uint64_t average, uint64_t vruntime);
static bool scheduler_thread_remove_internal(
	struct process_thread *thread);
static bool scheduler_thread_sleep_internal(
	struct process_thread *thread, uint64_t wakeup_ns);
static bool scheduler_thread_wake_internal(
	struct process_thread *thread);
static struct process_thread *scheduler_pick_next_internal(uint32_t cpu);

static struct process_thread *scheduler_runqueue_current(
	struct scheduler_runqueue *runqueue)
{
	return __atomic_load_n(&runqueue->current, __ATOMIC_ACQUIRE);
}

static void scheduler_sleep_queue_insert(struct process_thread *thread)
{
	thread->sleep_prev = NULL;
	thread->sleep_next = NULL;
	if (!sleep_queue ||
		thread->sleep_deadline < sleep_queue->sleep_deadline) {
		thread->sleep_next = sleep_queue;
		if (sleep_queue)
			sleep_queue->sleep_prev = thread;
		sleep_queue = thread;
		return;
	}

	struct process_thread *prev = sleep_queue;
	while (prev->sleep_next &&
		   prev->sleep_next->sleep_deadline <= thread->sleep_deadline)
		prev = prev->sleep_next;
	thread->sleep_next = prev->sleep_next;
	thread->sleep_prev = prev;
	if (prev->sleep_next)
		prev->sleep_next->sleep_prev = thread;
	prev->sleep_next = thread;
}

static void scheduler_sleep_queue_remove(struct process_thread *thread)
{
	if (thread->sleep_prev)
		thread->sleep_prev->sleep_next = thread->sleep_next;
	else
		sleep_queue = thread->sleep_next;
	if (thread->sleep_next)
		thread->sleep_next->sleep_prev = thread->sleep_prev;
	thread->sleep_prev = NULL;
	thread->sleep_next = NULL;
	thread->sleep_deadline = 0;
}

struct scheduler_invariants scheduler_get_invariants(void)
{
	struct scheduler_invariants result = { 0 };
	uint32_t active_cpus = scheduler_cpu_count();

	for (uint32_t cpu = 0; cpu < active_cpus; cpu++) {
		struct scheduler_runqueue *runqueue = &runqueues[cpu];
		if (!scheduler_runqueue_lock(runqueue))
			return result;
		runqueues[cpu].lock_owner = cpu;
		result.runqueue_entries += runqueue->count;

		struct process_thread *current =
			scheduler_runqueue_current(runqueue);
		if (current) {
			result.running++;
			if (current->cpu != cpu ||
				!(__atomic_load_n(&current->cpu_affinity,
								  __ATOMIC_ACQUIRE) &
				  (UINT64_C(1) << cpu)))
				result.invalid_current_entries++;
		}

		for (size_t i = 0; i < runqueue->count; i++) {
			struct process_thread *thread = runqueue->heap[i];
			if (!thread)
				continue;
			if (thread == current)
				result.duplicate_runnable_entries++;
			if (thread->cpu != cpu ||
				!(__atomic_load_n(&thread->cpu_affinity,
								  __ATOMIC_ACQUIRE) &
				  (UINT64_C(1) << cpu)))
				result.affinity_violations++;
			if (!thread->on_rq || !thread->runnable)
				result.invalid_current_entries++;
			if (thread->state == THREAD_STATE_READY)
				result.runnable++;
			else if (thread->state == THREAD_STATE_BLOCKED)
				result.blocked++;
			else if (thread->state == THREAD_STATE_SLEEPING)
				result.sleeping++;
			else if (thread->state == THREAD_STATE_EXITED)
				result.exited++;
		}
		runqueues[cpu].lock_owner = UINT32_MAX;
		scheduler_runqueue_unlock(runqueue);
	}

	spinlock_acquire(&sleep_queue_lock);
	struct process_thread *sleep_prev = NULL;
	uint64_t last_deadline = 0;
	for (struct process_thread *thread = sleep_queue;
		 thread; thread = thread->sleep_next) {
		result.sleep_queue_entries++;
		if (!thread->sleep_deadline ||
			thread->state != THREAD_STATE_SLEEPING ||
			thread->sleep_prev != sleep_prev ||
			thread->sleep_deadline < last_deadline)
			result.invalid_current_entries++;
		sleep_prev = thread;
		last_deadline = thread->sleep_deadline;
	}
	spinlock_release(&sleep_queue_lock);
	return result;
}

static bool scheduler_thread_state_transition_unlocked(
	struct process_thread *thread, thread_state_t expected, thread_state_t next)
{
	if (!thread)
		return false;
	thread_state_t state =
		__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE);
	if (state != expected)
		return false;
	bool changed =
		__atomic_compare_exchange_n(&thread->state, &state, next,
									false, __ATOMIC_ACQ_REL,
									__ATOMIC_ACQUIRE);
	if (changed)
		__atomic_store_n(&thread->needs_reschedule, true,
						 __ATOMIC_RELEASE);
	return changed;
}

bool scheduler_thread_state_transition(struct process_thread *thread,
									   thread_state_t expected,
									   thread_state_t next)
{
	irqlock_acquire(&transition_lock);
	bool changed =
		scheduler_thread_state_transition_unlocked(thread, expected, next);
	irqlock_release(&transition_lock);
	return changed;
}

void switch_thread_context(struct process_thread *prev,
						   struct process_thread *next)
{
	if (!prev || !next)
		return;
	switch_task(&prev->context, &next->context);
}

void scheduler_note_syscall(struct process_thread *thread)
{
	if (!thread)
		return;
	thread->in_syscall = true;
}

static void scheduler_stress_kernel_thread(void)
{
	for (;;) {
		scheduler_block_current(UINT64_MAX);
	}
}

void scheduler_irq_preempt(struct interrupt_frame *frame)
{
	uint32_t cpu = cpu_get_current_id();
	if (cpu >= CONFIG_CPU_MAX_COUNT || !frame)
		return;
	if (!scheduler_ready())
		return;
	if (!preemption_enabled[cpu])
		return;

	irqlock_acquire(&transition_lock);
	struct scheduler_runqueue *runqueue = &runqueues[cpu];
	if (!scheduler_runqueue_lock(runqueue)) {
		irqlock_release(&transition_lock);
		return;
	}
	bool pending =
		__atomic_load_n(&runqueue->preempt_pending, __ATOMIC_ACQUIRE);
	scheduler_runqueue_unlock(runqueue);
	if (!pending) {
		irqlock_release(&transition_lock);
		return;
	}

	struct process_thread *current = scheduler_current(cpu);
	if (!current) {
		irqlock_release(&transition_lock);
		return;
	}

	if (!current->idle &&
		__atomic_load_n(&current->state, __ATOMIC_ACQUIRE) !=
			THREAD_STATE_EXITED) {
		__atomic_store_n(&current->state, THREAD_STATE_READY,
						 __ATOMIC_RELEASE);
		__atomic_store_n(&current->runnable, true, __ATOMIC_RELEASE);
		__atomic_store_n(&current->on_rq, false, __ATOMIC_RELEASE);
		if (!scheduler_thread_add_internal(current, cpu)) {
			irqlock_release(&transition_lock);
			return;
		}
	}

	struct process_thread *next = scheduler_pick_next_internal(cpu);
	if (!next)
		next = idle_threads[cpu];
	if (!next) {
		irqlock_release(&transition_lock);
		return;
	}

	scheduler_set_current(cpu, next);
	process_set_current(next->process);
	gdt_set_kernel_stack(next->context.kernel_rsp0);
	irqlock_release(&transition_lock);
	scheduler_timer_update();

	__atomic_add_fetch(&scheduler_stats.preempt_count, 1,
					   __ATOMIC_RELAXED);
	if (next != current)
		switch_thread_context(current, next);
}

uint32_t scheduler_cpu_count(void)
{
	extern size_t cpu_count;
	return cpu_count < CONFIG_CPU_MAX_COUNT
			   ? (uint32_t)cpu_count
			   : CONFIG_CPU_MAX_COUNT;
}

static uint64_t scheduler_affinity_mask(uint32_t cpu)
{
	return cpu < 64 ? (1ULL << cpu) : 0;
}

static uint32_t scheduler_best_cpu(struct process_thread *thread)
{
	uint32_t active_cpus = scheduler_cpu_count();
	uint32_t preferred =
		thread->cpu < active_cpus ? thread->cpu : 0;
	uint32_t selected = preferred;
	uint32_t selected_load = UINT32_MAX;

	for (uint32_t cpu = 0; cpu < active_cpus; cpu++) {
		if (!(__atomic_load_n(&thread->cpu_affinity,
							  __ATOMIC_ACQUIRE) &
			  scheduler_affinity_mask(cpu)))
			continue;
		uint32_t load = scheduler_cpu_load(cpu);
		if (load < selected_load) {
			selected = cpu;
			selected_load = load;
		}
	}

	if (selected_load == UINT32_MAX)
		selected = preferred;
	return selected;
}

static uint64_t scheduler_now_ns(void)
{
	return get_ns();
}

static uint64_t scheduler_normalize_slice(uint32_t weight)
{
	(void)weight;
	uint64_t slice = SCHEDULER_BASE_SLICE_NS;
	if (slice < SCHEDULER_MIN_SLICE_NS)
		slice = SCHEDULER_MIN_SLICE_NS;
	if (slice > SCHEDULER_MAX_SLICE_NS)
		slice = SCHEDULER_MAX_SLICE_NS;
	return slice;
}

static uint32_t scheduler_effective_weight(uint32_t weight)
{
	if (weight == 0)
		return SCHEDULER_DEFAULT_WEIGHT;
	return weight > SCHEDULER_MAX_WEIGHT
			   ? SCHEDULER_MAX_WEIGHT
			   : weight;
}

static uint64_t scheduler_virtual_slice(struct process_thread *thread)
{
	uint64_t slice = thread->time_slice_ns
						 ? thread->time_slice_ns
						 : SCHEDULER_BASE_SLICE_NS;
	uint64_t weight = scheduler_effective_weight(thread->weight);
	return (slice / weight) * SCHEDULER_DEFAULT_WEIGHT +
		   ((slice % weight) * SCHEDULER_DEFAULT_WEIGHT) / weight;
}

static void scheduler_update_deadline(struct process_thread *thread)
{
	thread->time_slice_ns =
		scheduler_normalize_slice(thread->weight);
	uint64_t virtual_slice = scheduler_virtual_slice(thread);
	thread->deadline =
		thread->vruntime > UINT64_MAX - virtual_slice
			? UINT64_MAX
			: thread->vruntime + virtual_slice;
}

static bool scheduler_deadline_before(struct process_thread *left,
									  struct process_thread *right)
{
	if (!left)
		return false;
	if (!right)
		return true;
	if (left->deadline != right->deadline)
		return left->deadline < right->deadline;
	return left->vruntime < right->vruntime;
}

static void scheduler_heap_swap(struct scheduler_runqueue *runqueue,
								size_t left, size_t right)
{
	struct process_thread *temporary =
		runqueue->heap[left];
	runqueue->heap[left] = runqueue->heap[right];
	runqueue->heap[right] = temporary;
}

static void scheduler_heap_push(struct scheduler_runqueue *runqueue,
								struct process_thread *thread)
{
	size_t index = runqueue->count++;
	runqueue->heap[index] = thread;

	while (index > 0) {
		size_t parent = (index - 1) / 2;
		if (!scheduler_deadline_before(runqueue->heap[index],
									   runqueue->heap[parent]))
			break;
		scheduler_heap_swap(runqueue, index, parent);
		index = parent;
	}
}

static struct process_thread *scheduler_heap_pop(
	struct scheduler_runqueue *runqueue)
{
	if (runqueue->count == 0)
		return NULL;

	struct process_thread *root = runqueue->heap[0];
	runqueue->count--;
	if (runqueue->count == 0)
		return root;

	runqueue->heap[0] = runqueue->heap[runqueue->count];
	size_t index = 0;
	for (;;) {
		size_t left = index * 2 + 1;
		if (left >= runqueue->count)
			break;
		size_t right = left + 1;
		size_t smallest = left;
		if (right < runqueue->count &&
			scheduler_deadline_before(runqueue->heap[right],
									  runqueue->heap[left]))
			smallest = right;
		if (!scheduler_deadline_before(runqueue->heap[smallest],
									   runqueue->heap[index]))
			break;
		scheduler_heap_swap(runqueue, index, smallest);
		index = smallest;
	}
	return root;
}

static bool scheduler_heap_remove(struct scheduler_runqueue *runqueue,
								  struct process_thread *thread)
{
	size_t found = runqueue->count;
	for (size_t i = 0; i < runqueue->count; i++) {
		if (runqueue->heap[i] == thread) {
			found = i;
			break;
		}
	}
	if (found == runqueue->count)
		return false;

	runqueue->count--;
	if (found != runqueue->count) {
		runqueue->heap[found] = runqueue->heap[runqueue->count];

		size_t index = found;
		while (index > 0) {
			size_t parent = (index - 1) / 2;
			if (!scheduler_deadline_before(runqueue->heap[index],
										   runqueue->heap[parent]))
				break;
			scheduler_heap_swap(runqueue, index, parent);
			index = parent;
		}

		while (index * 2 + 1 < runqueue->count) {
			size_t left = index * 2 + 1;
			size_t right = left + 1;
			size_t smallest = left;
			if (right < runqueue->count &&
				scheduler_deadline_before(runqueue->heap[right],
										  runqueue->heap[left]))
				smallest = right;
			if (!scheduler_deadline_before(runqueue->heap[smallest],
										   runqueue->heap[index]))
				break;
			scheduler_heap_swap(runqueue, index, smallest);
			index = smallest;
		}
	}
	return true;
}

static void scheduler_account(struct scheduler_runqueue *runqueue,
							  struct process_thread *thread,
							  uint64_t now_ns)
{
	if (!thread || thread->run_start_ns == 0 || now_ns <= thread->run_start_ns)
		return;

	uint64_t elapsed = now_ns - thread->run_start_ns;
	uint64_t weight = scheduler_effective_weight(thread->weight);
	uint64_t whole = elapsed / weight;
	uint64_t remainder = elapsed % weight;
	uint64_t weighted_runtime;
	if (whole > UINT64_MAX / SCHEDULER_DEFAULT_WEIGHT) {
		weighted_runtime = UINT64_MAX;
	} else {
		uint64_t base = whole * SCHEDULER_DEFAULT_WEIGHT;
		uint64_t extra =
			(remainder * SCHEDULER_DEFAULT_WEIGHT) / weight;
		weighted_runtime =
			base > UINT64_MAX - extra ? UINT64_MAX : base + extra;
	}
	thread->vruntime =
		thread->vruntime > UINT64_MAX - weighted_runtime
			? UINT64_MAX
			: thread->vruntime + weighted_runtime;
	thread->lag = scheduler_compute_lag(
		scheduler_average_vruntime(runqueue), thread->vruntime);
	thread->run_start_ns = now_ns;
}

static uint64_t scheduler_average_vruntime(
	struct scheduler_runqueue *runqueue)
{
	uint64_t total_weight = 0;

	for (size_t i = 0; i < runqueue->count; i++) {
		struct process_thread *thread = runqueue->heap[i];
		if (!thread || !thread->on_rq ||
			thread->state != THREAD_STATE_READY)
			continue;
		total_weight += scheduler_effective_weight(thread->weight);
	}

	struct process_thread *current =
		scheduler_runqueue_current(runqueue);
	if (current && !current->idle &&
		current->state == THREAD_STATE_RUNNING) {
		total_weight += scheduler_effective_weight(current->weight);
	}

	if (total_weight == 0)
		return runqueue->minimum_vruntime;

	uint64_t average = 0;
	for (size_t i = 0; i <= runqueue->count; i++) {
		struct process_thread *thread =
			i == runqueue->count ? current : runqueue->heap[i];
		if (!thread || (i != runqueue->count &&
						(!thread->on_rq ||
						 thread->state != THREAD_STATE_READY)) ||
			(i == runqueue->count &&
			 (thread->idle || thread->state != THREAD_STATE_RUNNING)))
			continue;
		uint64_t weight = scheduler_effective_weight(thread->weight);
		average += (thread->vruntime / total_weight) * weight;
		average += ((thread->vruntime % total_weight) * weight) /
				   total_weight;
	}
	return average;
}

static int64_t scheduler_compute_lag(uint64_t average, uint64_t vruntime)
{
	if (average >= vruntime) {
		uint64_t lag = average - vruntime;
		return lag > INT64_MAX ? INT64_MAX : (int64_t)lag;
	}
	uint64_t lag = vruntime - average;
	return lag > INT64_MAX ? INT64_MIN : -(int64_t)lag;
}

static bool scheduler_thread_eligible(struct scheduler_runqueue *runqueue,
									  struct process_thread *thread,
									  uint64_t average_vruntime)
{
	if (!thread || thread->state != THREAD_STATE_READY ||
		!thread->on_rq)
		return false;
	(void)runqueue;
	return thread->vruntime <= average_vruntime;
}

static void scheduler_update_minimum_vruntime(
	struct scheduler_runqueue *runqueue)
{
	uint64_t minimum = UINT64_MAX;
	for (size_t i = 0; i < runqueue->count; i++) {
		struct process_thread *thread = runqueue->heap[i];
		if (thread && thread->on_rq &&
			thread->state == THREAD_STATE_READY &&
			thread->vruntime < minimum)
			minimum = thread->vruntime;
	}

	struct process_thread *current =
		scheduler_runqueue_current(runqueue);
	if (current && !current->idle &&
		current->state == THREAD_STATE_RUNNING &&
		current->vruntime < minimum)
		minimum = current->vruntime;

	if (minimum != UINT64_MAX &&
		minimum > runqueue->minimum_vruntime)
		runqueue->minimum_vruntime = minimum;
	runqueue->average_vruntime =
		scheduler_average_vruntime(runqueue);
}

void scheduler_init(void)
{
	if (scheduler_initialized)
		return;

	spinlock_init(&sleep_queue_lock);
	irqlock_init(&transition_lock);
	for (size_t cpu = 0; cpu < CONFIG_CPU_MAX_COUNT; cpu++) {
		irqlock_init(&runqueues[cpu].lock);
		runqueues[cpu].minimum_vruntime = 0;
		runqueues[cpu].average_vruntime = 0;
		preemption_enabled[cpu] = true;
	}

	struct process *init = process_manager_init_process();
	uint32_t active_cpus = scheduler_cpu_count();
	for (uint32_t cpu = 0; cpu < active_cpus; cpu++) {
		struct process *idle_process =
			process_create_kernel_thread(init, "idle",
										 (uintptr_t)scheduler_idle_loop, cpu);
		if (!idle_process || !idle_process->main_thread)
			kpanicf(NULL, "sched: failed to create idle thread for cpu%u",
					cpu);

		struct process_thread *idle = idle_process->main_thread;
		idle->cpu = cpu;
		idle->cpu_affinity = scheduler_affinity_mask(cpu);
		idle->idle = true;
		idle->runnable = true;
		idle->state = THREAD_STATE_RUNNING;
		idle_threads[cpu] = idle;
		scheduler_set_current(cpu, idle);
	}
	scheduler_initialized = true;
	for (uint32_t cpu = 1; cpu < active_cpus; cpu++)
		scheduler_wake_cpu(cpu);
}

bool scheduler_ready(void)
{
	return __atomic_load_n(&scheduler_initialized, __ATOMIC_ACQUIRE);
}

static bool scheduler_thread_add_internal(struct process_thread *thread,
										 uint32_t target_cpu)
{
	if (!scheduler_initialized || !thread || thread->on_rq)
		return false;
	if (thread->process &&
		__atomic_load_n(&thread->process->state, __ATOMIC_ACQUIRE) >=
			PROCESS_STATE_ZOMBIE)
		return false;
	thread_state_t state =
		__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE);
	if (state != THREAD_STATE_CREATED &&
		state != THREAD_STATE_BLOCKED &&
		state != THREAD_STATE_SLEEPING &&
		state != THREAD_STATE_RUNNING &&
		state != THREAD_STATE_READY)
		return false;
	if (!__atomic_compare_exchange_n(&thread->state, &state,
									  THREAD_STATE_READY,
									  false, __ATOMIC_ACQ_REL,
									  __ATOMIC_ACQUIRE) &&
		__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE) !=
			THREAD_STATE_READY)
		return false;

	uint32_t cpu = target_cpu;
	if (cpu >= scheduler_cpu_count() ||
		!(__atomic_load_n(&thread->cpu_affinity, __ATOMIC_ACQUIRE) &
		  scheduler_affinity_mask(cpu)))
		cpu = scheduler_best_cpu(thread);
	if (cpu >= CONFIG_CPU_MAX_COUNT) {
		if (state != THREAD_STATE_READY)
			__atomic_store_n(&thread->state, state, __ATOMIC_RELEASE);
		return false;
	}

	struct scheduler_runqueue *runqueue = &runqueues[cpu];
	if (!scheduler_runqueue_lock(runqueue)) {
		if (state != THREAD_STATE_READY)
			__atomic_store_n(&thread->state, state, __ATOMIC_RELEASE);
		return false;
	}
	runqueues[cpu].lock_owner = cpu;
	if (thread->on_rq ||
		__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE) !=
			THREAD_STATE_READY ||
		runqueue->count >= SCHEDULER_RUNQUEUE_CAPACITY) {
		if (state != THREAD_STATE_READY)
			__atomic_store_n(&thread->state, state, __ATOMIC_RELEASE);
		runqueues[cpu].lock_owner = UINT32_MAX;
		scheduler_runqueue_unlock(runqueue);
		return false;
	}

	thread->weight = scheduler_effective_weight(thread->weight);
	if (thread->lag > 0) {
		uint64_t credit = (uint64_t)thread->lag;
		if (credit > SCHEDULER_MAX_SLICE_NS)
			credit = SCHEDULER_MAX_SLICE_NS;
		uint64_t floor = runqueue->minimum_vruntime > credit
							 ? runqueue->minimum_vruntime - credit
							 : 0;
		if (thread->vruntime < floor)
			thread->vruntime = floor;
	} else if (thread->vruntime < runqueue->minimum_vruntime) {
		thread->vruntime = runqueue->minimum_vruntime;
	}
	scheduler_update_deadline(thread);
	thread->cpu = cpu;
	thread->runnable = true;
	thread->needs_reschedule = true;
	scheduler_heap_push(runqueue, thread);
	__atomic_store_n(&thread->on_rq, true, __ATOMIC_RELEASE);
	__atomic_store_n(&runqueue->preempt_pending, true, __ATOMIC_RELEASE);
	scheduler_update_minimum_vruntime(runqueue);
	thread->lag = scheduler_compute_lag(
		scheduler_average_vruntime(runqueue), thread->vruntime);
	runqueues[cpu].lock_owner = UINT32_MAX;
	scheduler_runqueue_unlock(runqueue);

	__atomic_add_fetch(&scheduler_stats.enqueue_count, 1,
					   __ATOMIC_RELAXED);
	if (cpu != cpu_get_current_id())
		scheduler_wake_cpu(cpu);
	return true;
}

bool scheduler_thread_add(struct process_thread *thread)
{
	irqlock_acquire(&transition_lock);
	bool added = scheduler_thread_add_internal(thread, UINT32_MAX);
	irqlock_release(&transition_lock);
	return added;
}

static bool scheduler_thread_remove_internal(struct process_thread *thread)
{
	if (!thread)
		return false;
	thread_state_t state =
		__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE);
	bool changed_state = state != THREAD_STATE_EXITED;
	if (changed_state) {
		thread_state_t expected = state;
		if (!__atomic_compare_exchange_n(&thread->state, &expected,
										  THREAD_STATE_EXITED,
										  false, __ATOMIC_ACQ_REL,
										  __ATOMIC_ACQUIRE))
			return false;
	}

	uint32_t cpu = thread->cpu < CONFIG_CPU_MAX_COUNT
					   ? thread->cpu
					   : 0;
	bool was_on_rq =
		__atomic_load_n(&thread->on_rq, __ATOMIC_ACQUIRE);
	struct scheduler_runqueue *runqueue = &runqueues[cpu];
	if (!scheduler_runqueue_lock(runqueue)) {
		if (changed_state)
			__atomic_store_n(&thread->state, state, __ATOMIC_RELEASE);
		return false;
	}
	runqueues[cpu].lock_owner = cpu;
	bool removed_from_sleep_queue = false;
	if (thread->sleep_deadline) {
		if (!spinlock_try_acquire(&sleep_queue_lock)) {
			runqueues[cpu].lock_owner = UINT32_MAX;
			scheduler_runqueue_unlock(runqueue);
			if (changed_state)
				__atomic_store_n(&thread->state, state,
								 __ATOMIC_RELEASE);
			return false;
		}
		scheduler_sleep_queue_remove(thread);
		thread->wakeup_ns = 0;
		removed_from_sleep_queue = true;
		spinlock_release(&sleep_queue_lock);
	}

	bool removed = scheduler_heap_remove(runqueue, thread);
	if (removed) {
		__atomic_store_n(&thread->on_rq, false, __ATOMIC_RELEASE);
		__atomic_store_n(&thread->runnable, false, __ATOMIC_RELEASE);
		__atomic_store_n(&thread->needs_reschedule, false,
						 __ATOMIC_RELEASE);
	}
	bool current = scheduler_runqueue_current(runqueue) == thread;
	if (current)
		__atomic_store_n(&runqueue->preempt_pending, true, __ATOMIC_RELEASE);
	runqueues[cpu].lock_owner = UINT32_MAX;
	scheduler_runqueue_unlock(runqueue);

	if (removed || removed_from_sleep_queue ||
		state == THREAD_STATE_EXITED ||
		state == THREAD_STATE_BLOCKED ||
		state == THREAD_STATE_CREATED || current ||
		(!was_on_rq && !current)) {
		__atomic_store_n(&thread->on_rq, false, __ATOMIC_RELEASE);
		__atomic_store_n(&thread->runnable, false, __ATOMIC_RELEASE);
		__atomic_add_fetch(&scheduler_stats.dequeue_count, 1,
						   __ATOMIC_RELAXED);
		if (current && cpu != cpu_get_current_id())
			scheduler_wake_cpu(cpu);
		return true;
	}

	if (changed_state)
		__atomic_store_n(&thread->state, state, __ATOMIC_RELEASE);
	return false;
}

bool scheduler_thread_remove(struct process_thread *thread)
{
	irqlock_acquire(&transition_lock);
	bool removed = scheduler_thread_remove_internal(thread);
	irqlock_release(&transition_lock);
	return removed;
}

static bool scheduler_thread_sleep_internal(struct process_thread *thread,
											uint64_t wakeup_ns)
{
	if (!thread)
		return false;
	thread_state_t state =
		__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE);
	if (state == THREAD_STATE_EXITED ||
		state == THREAD_STATE_SLEEPING ||
		state == THREAD_STATE_BLOCKED)
		return false;
	thread_state_t expected = state;
	if (!__atomic_compare_exchange_n(&thread->state, &expected,
									  THREAD_STATE_SLEEPING,
									  false, __ATOMIC_ACQ_REL,
									  __ATOMIC_ACQUIRE))
		return false;
	uint64_t old_sleep_deadline = thread->sleep_deadline;
	uint64_t old_wakeup_ns = thread->wakeup_ns;

	uint32_t cpu = thread->cpu;
	if (cpu >= scheduler_cpu_count()) {
		__atomic_store_n(&thread->state, state, __ATOMIC_RELEASE);
		return false;
	}
	struct scheduler_runqueue *runqueue = &runqueues[cpu];
	if (!scheduler_runqueue_lock(runqueue)) {
		__atomic_store_n(&thread->state, state, __ATOMIC_RELEASE);
		return false;
	}
	runqueues[cpu].lock_owner = cpu;
	bool removed = scheduler_heap_remove(runqueue, thread);
	if (removed) {
		__atomic_store_n(&thread->on_rq, false, __ATOMIC_RELEASE);
		__atomic_store_n(&thread->runnable, false, __ATOMIC_RELEASE);
		thread->wakeup_ns = wakeup_ns;
		if (wakeup_ns) {
			thread->sleep_deadline = wakeup_ns;
			if (!spinlock_try_acquire(&sleep_queue_lock)) {
				scheduler_heap_push(runqueue, thread);
				__atomic_store_n(&thread->on_rq, true, __ATOMIC_RELEASE);
				__atomic_store_n(&thread->runnable, true, __ATOMIC_RELEASE);
				thread->sleep_deadline = old_sleep_deadline;
				thread->wakeup_ns = old_wakeup_ns;
				__atomic_store_n(&thread->state, state, __ATOMIC_RELEASE);
				runqueues[cpu].lock_owner = UINT32_MAX;
				scheduler_runqueue_unlock(runqueue);
				return false;
			}
			scheduler_sleep_queue_insert(thread);
			spinlock_release(&sleep_queue_lock);
		}
	} else {
		__atomic_store_n(&thread->state, state, __ATOMIC_RELEASE);
	}
	runqueues[cpu].lock_owner = UINT32_MAX;
	scheduler_runqueue_unlock(runqueue);

	if (removed) {
		__atomic_add_fetch(&scheduler_stats.sleep_count, 1,
						   __ATOMIC_RELAXED);
	}
	return removed;
}

bool scheduler_thread_sleep(struct process_thread *thread,
							uint64_t wakeup_ns)
{
	irqlock_acquire(&transition_lock);
	bool slept = scheduler_thread_sleep_internal(thread, wakeup_ns);
	irqlock_release(&transition_lock);
	return slept;
}

static bool scheduler_thread_wake_internal(struct process_thread *thread)
{
	if (!thread)
		return false;
	thread_state_t state =
		__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE);
	if (state != THREAD_STATE_SLEEPING &&
		state != THREAD_STATE_BLOCKED)
		return false;
	uint64_t old_sleep_deadline = thread->sleep_deadline;
	uint64_t old_wakeup_ns = thread->wakeup_ns;
	bool old_needs_reschedule = thread->needs_reschedule;
	if (!scheduler_thread_state_transition_unlocked(
			thread, THREAD_STATE_BLOCKED, THREAD_STATE_READY) &&
		!scheduler_thread_state_transition_unlocked(
			thread, THREAD_STATE_SLEEPING, THREAD_STATE_READY))
		return false;
	thread->wakeup_ns = 0;
	thread->needs_reschedule = true;
	if (thread->sleep_deadline) {
		if (!spinlock_try_acquire(&sleep_queue_lock)) {
			__atomic_store_n(&thread->state, state, __ATOMIC_RELEASE);
			thread->wakeup_ns = old_wakeup_ns;
			return false;
		}
		scheduler_sleep_queue_remove(thread);
		spinlock_release(&sleep_queue_lock);
	}
	thread->cpu = scheduler_best_cpu(thread);
	bool added = scheduler_thread_add_internal(thread, UINT32_MAX);
	if (added) {
		__atomic_add_fetch(&scheduler_stats.wake_count, 1,
						   __ATOMIC_RELAXED);
	} else {
		__atomic_store_n(&thread->state, state, __ATOMIC_RELEASE);
		thread->wakeup_ns = old_wakeup_ns;
		thread->needs_reschedule = old_needs_reschedule;
		if (old_sleep_deadline) {
			thread->sleep_deadline = old_sleep_deadline;
			spinlock_acquire(&sleep_queue_lock);
			scheduler_sleep_queue_insert(thread);
			spinlock_release(&sleep_queue_lock);
		}
	}
	return added;
}

bool scheduler_thread_wake(struct process_thread *thread)
{
	irqlock_acquire(&transition_lock);
	bool woke = scheduler_thread_wake_internal(thread);
	irqlock_release(&transition_lock);
	return woke;
}

bool scheduler_thread_yield(struct process_thread *thread)
{
	irqlock_acquire(&transition_lock);
	if (!thread)
	{
		irqlock_release(&transition_lock);
		return false;
	}
	thread_state_t state =
		__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE);
	if (state != THREAD_STATE_RUNNING &&
		state != THREAD_STATE_READY) {
		irqlock_release(&transition_lock);
		return false;
	}
	if (!scheduler_thread_remove_internal(thread)) {
		irqlock_release(&transition_lock);
		return false;
	}
	uint64_t virtual_slice = scheduler_virtual_slice(thread);
	thread->vruntime =
		thread->vruntime > UINT64_MAX - virtual_slice
			? UINT64_MAX
			: thread->vruntime + virtual_slice;
	scheduler_update_deadline(thread);
	__atomic_store_n(&thread->state, THREAD_STATE_READY,
					 __ATOMIC_RELEASE);
	thread->needs_reschedule = true;
	bool added = scheduler_thread_add_internal(thread, UINT32_MAX);
	if (added) {
		__atomic_add_fetch(&scheduler_stats.yield_count, 1,
						   __ATOMIC_RELAXED);
	}
	irqlock_release(&transition_lock);
	return added;
}

static void scheduler_trace(const char *phase, struct process_thread *thread,
							uint32_t cpu)
{
	(void)phase;
	(void)thread;
	(void)cpu;
}

void scheduler_tick(uint64_t now_ns)
{
	uint32_t cpu = cpu_get_current_id();
	if (cpu >= CONFIG_CPU_MAX_COUNT)
		return;
	irqlock_acquire(&transition_lock);

	struct scheduler_runqueue *runqueue = &runqueues[cpu];
	if (!scheduler_runqueue_lock(runqueue)) {
		irqlock_release(&transition_lock);
		return;
	}
	runqueues[cpu].lock_owner = cpu;
	struct process_thread *current =
		scheduler_runqueue_current(runqueue);
	if (current) {
		scheduler_account(runqueue, current, now_ns);
		scheduler_update_minimum_vruntime(runqueue);
		if (current->slice_deadline_ns &&
			now_ns >= current->slice_deadline_ns) {
			__atomic_store_n(&runqueue->preempt_pending, true,
							 __ATOMIC_RELEASE);
			__atomic_add_fetch(&scheduler_stats.preempt_count, 1,
							   __ATOMIC_RELAXED);
		}
	}
	runqueues[cpu].lock_owner = UINT32_MAX;
	scheduler_runqueue_unlock(runqueue);

	if (!spinlock_try_acquire(&sleep_queue_lock)) {
		irqlock_release(&transition_lock);
		return;
	}
	struct process_thread *thread = sleep_queue;
	struct process_thread *expired = NULL;
	while (thread) {
		struct process_thread *next = thread->sleep_next;
		if (thread->sleep_deadline && now_ns >= thread->sleep_deadline) {
			scheduler_sleep_queue_remove(thread);
			thread->sleep_next = expired;
			expired = thread;
		} else {
			break;
		}
		thread = next;
	}
	spinlock_release(&sleep_queue_lock);
	irqlock_release(&transition_lock);

	while (expired) {
		struct process_thread *next = expired->sleep_next;
		expired->sleep_deadline = 0;
		scheduler_thread_wake(expired);
		expired = next;
	}

	if (now_ns - last_balance_ns[cpu] >= 100000000ULL) {
		last_balance_ns[cpu] = now_ns;
		scheduler_balance();
	}
	scheduler_timer_update();
}

void scheduler_schedule(void)
{
	uint32_t cpu = cpu_get_current_id();
	if (cpu >= CONFIG_CPU_MAX_COUNT)
		return;

	struct scheduler_runqueue *runqueue = &runqueues[cpu];
	irqlock_acquire(&transition_lock);
	struct process_thread *current =
		scheduler_current(cpu);
	if (!current)
		current = idle_threads[cpu];
	uint64_t now_ns = scheduler_now_ns();

	if (current && !current->idle &&
		current->state != THREAD_STATE_EXITED &&
		current->state != THREAD_STATE_BLOCKED) {
		if (!scheduler_runqueue_lock(runqueue)) {
			irqlock_release(&transition_lock);
			return;
		}
		scheduler_account(runqueue, current, now_ns);
		scheduler_update_minimum_vruntime(runqueue);
		scheduler_runqueue_unlock(runqueue);

		current->runnable = true;
		__atomic_store_n(&current->state, THREAD_STATE_READY,
						 __ATOMIC_RELEASE);
		__atomic_store_n(&current->on_rq, false, __ATOMIC_RELEASE);
		scheduler_thread_add_internal(current, cpu);
	}

	struct process_thread *next = scheduler_pick_next_internal(cpu);
	if (!next)
		next = idle_threads[cpu];
	if (!next || next == current) {
		if (scheduler_runqueue_lock(runqueue)) {
			__atomic_store_n(&runqueue->preempt_pending, false,
							 __ATOMIC_RELEASE);
			if (current)
				__atomic_store_n(&current->needs_reschedule, false,
								 __ATOMIC_RELEASE);
			scheduler_runqueue_unlock(runqueue);
		}
		irqlock_release(&transition_lock);
		scheduler_timer_update();
		return;
	}

	scheduler_set_current(cpu, next);
	process_set_current(next->process);
	gdt_set_kernel_stack(next->context.kernel_rsp0);
	irqlock_release(&transition_lock);
	scheduler_timer_update();
	switch_thread_context(current, next);
}

void scheduler_yield(void)
{
	uint32_t cpu = cpu_get_current_id();
	struct process_thread *current =
		scheduler_current(cpu);
	if (!current || current->idle)
		return;

	current->vruntime += current->time_slice_ns;
	scheduler_update_deadline(current);
	scheduler_schedule();
}

bool scheduler_block_current(uint64_t wakeup_ns)
{
	irqlock_acquire(&transition_lock);
	uint32_t cpu = cpu_get_current_id();
	struct process_thread *current =
		scheduler_current(cpu);
	if (!current || current->idle) {
		irqlock_release(&transition_lock);
		return false;
	}

	struct scheduler_runqueue *runqueue = &runqueues[cpu];
	if (!scheduler_runqueue_lock(runqueue)) {
		irqlock_release(&transition_lock);
		return false;
	}
	bool timed = wakeup_ns != 0 && wakeup_ns != UINT64_MAX;
	if (timed && !spinlock_try_acquire(&sleep_queue_lock)) {
		scheduler_runqueue_unlock(runqueue);
		irqlock_release(&transition_lock);
		return false;
	}
	uint64_t now_ns = scheduler_now_ns();
	scheduler_account(runqueue, current, now_ns);
	current->lag = scheduler_compute_lag(
		scheduler_average_vruntime(runqueue), current->vruntime);
	__atomic_store_n(&current->on_rq, false, __ATOMIC_RELEASE);
	__atomic_store_n(&current->runnable, false, __ATOMIC_RELEASE);
	__atomic_store_n(&current->state,
					 timed ? THREAD_STATE_SLEEPING : THREAD_STATE_BLOCKED,
					 __ATOMIC_RELEASE);
	current->wakeup_ns = wakeup_ns;
	current->slice_deadline_ns = 0;
	if (timed) {
		current->sleep_deadline = wakeup_ns;
		scheduler_sleep_queue_insert(current);
		spinlock_release(&sleep_queue_lock);
	}
	__atomic_store_n(&runqueue->current, NULL, __ATOMIC_RELEASE);
	scheduler_update_minimum_vruntime(runqueue);
	scheduler_runqueue_unlock(runqueue);
	irqlock_release(&transition_lock);

	__atomic_add_fetch(&scheduler_stats.sleep_count, 1,
					   __ATOMIC_RELAXED);
	scheduler_schedule();
	return true;
}

bool scheduler_set_affinity(struct process_thread *thread,
							uint64_t affinity)
{
	irqlock_acquire(&transition_lock);
	if (!thread || affinity == 0) {
		irqlock_release(&transition_lock);
		return false;
	}
	uint32_t active_cpus = scheduler_cpu_count();
	uint64_t active_mask =
		active_cpus >= 64
			? UINT64_MAX
			: (UINT64_C(1) << active_cpus) - 1;
	uint64_t new_affinity = affinity & active_mask;
	if (new_affinity == 0) {
		irqlock_release(&transition_lock);
		return false;
	}

	uint32_t source_cpu =
		thread->cpu < active_cpus ? thread->cpu : 0;
	thread_state_t state =
		__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE);
	if (state == THREAD_STATE_RUNNING &&
		scheduler_runqueue_current(&runqueues[source_cpu]) == thread &&
		!(new_affinity & scheduler_affinity_mask(source_cpu)))
	{
		irqlock_release(&transition_lock);
		return false;
	}

	if (__atomic_load_n(&thread->on_rq, __ATOMIC_ACQUIRE) &&
		!(new_affinity & scheduler_affinity_mask(source_cpu))) {
		uint32_t destination_cpu = UINT32_MAX;
		uint32_t destination_load = UINT32_MAX;
		for (uint32_t cpu = 0; cpu < active_cpus; cpu++) {
			if (!(new_affinity & scheduler_affinity_mask(cpu)))
				continue;
			uint32_t load = scheduler_cpu_load(cpu);
			if (load < destination_load) {
				destination_cpu = cpu;
				destination_load = load;
			}
		}
		if (destination_cpu == UINT32_MAX) {
			irqlock_release(&transition_lock);
			return false;
		}

		struct scheduler_runqueue *source = &runqueues[source_cpu];
		struct scheduler_runqueue *destination =
			&runqueues[destination_cpu];
		uint32_t lower_cpu =
			source_cpu < destination_cpu ? source_cpu : destination_cpu;
		uint32_t upper_cpu =
			source_cpu < destination_cpu ? destination_cpu : source_cpu;
		struct scheduler_runqueue *lower = &runqueues[lower_cpu];
		struct scheduler_runqueue *upper = &runqueues[upper_cpu];
		if (!scheduler_runqueue_lock(lower)) {
			irqlock_release(&transition_lock);
			return false;
		}
		if (!scheduler_runqueue_lock(upper)) {
			scheduler_runqueue_unlock(lower);
			irqlock_release(&transition_lock);
			return false;
		}

		bool migrated = false;
		if (thread->cpu == source_cpu && thread->on_rq &&
			thread->state == THREAD_STATE_READY &&
			scheduler_heap_remove(source, thread)) {
			__atomic_store_n(&thread->cpu_affinity, new_affinity,
							 __ATOMIC_RELEASE);
			thread->cpu = destination_cpu;
			if (thread->vruntime < destination->minimum_vruntime)
				thread->vruntime =
					destination->minimum_vruntime;
			scheduler_update_deadline(thread);
			__atomic_store_n(&thread->on_rq, false, __ATOMIC_RELEASE);
			scheduler_heap_push(destination, thread);
			__atomic_store_n(&thread->on_rq, true, __ATOMIC_RELEASE);
			scheduler_update_minimum_vruntime(source);
			scheduler_update_minimum_vruntime(destination);
			__atomic_store_n(&destination->preempt_pending, true,
							 __ATOMIC_RELEASE);
			migrated = true;
		}
		scheduler_runqueue_unlock(upper);
		scheduler_runqueue_unlock(lower);
		irqlock_release(&transition_lock);
		if (migrated)
			scheduler_wake_cpu(destination_cpu);
		return migrated;
	}

	__atomic_store_n(&thread->cpu_affinity, new_affinity,
					 __ATOMIC_RELEASE);
	if (!__atomic_load_n(&thread->on_rq, __ATOMIC_ACQUIRE) &&
		state != THREAD_STATE_RUNNING) {
		uint32_t destination_cpu = UINT32_MAX;
		uint32_t destination_load = UINT32_MAX;
		for (uint32_t cpu = 0; cpu < active_cpus; cpu++) {
			if (!(new_affinity & scheduler_affinity_mask(cpu)))
				continue;
			uint32_t load = scheduler_cpu_load(cpu);
			if (load < destination_load) {
				destination_cpu = cpu;
				destination_load = load;
			}
		}
		if (destination_cpu != UINT32_MAX)
			thread->cpu = destination_cpu;
	}
	irqlock_release(&transition_lock);
	return true;
}

uint64_t scheduler_cpu_affinity(struct process_thread *thread)
{
	return thread
			   ? __atomic_load_n(&thread->cpu_affinity, __ATOMIC_ACQUIRE)
			   : 0;
}

uint32_t scheduler_cpu_load(uint32_t cpu)
{
	if (cpu >= CONFIG_CPU_MAX_COUNT)
		return UINT32_MAX;
	struct scheduler_runqueue *runqueue = &runqueues[cpu];
	if (!scheduler_runqueue_lock(runqueue))
		return UINT32_MAX;
	uint32_t load = (uint32_t)runqueue->count;
	scheduler_runqueue_unlock(runqueue);
	return load;
}

void scheduler_balance(void)
{
	irqlock_acquire(&transition_lock);
	uint32_t active_cpus = scheduler_cpu_count();
	if (active_cpus < 2) {
		irqlock_release(&transition_lock);
		return;
	}

	uint32_t least_cpu = 0;
	uint32_t busiest_cpu = 0;
	uint32_t least_load = UINT32_MAX;
	uint32_t busiest_load = 0;
	for (uint32_t cpu = 0; cpu < active_cpus; cpu++) {
		uint32_t load = scheduler_cpu_load(cpu);
		if (load < least_load) {
			least_load = load;
			least_cpu = cpu;
		}
		if (load > busiest_load) {
			busiest_load = load;
			busiest_cpu = cpu;
		}
	}

	if (busiest_load == 0 ||
		busiest_load <= least_load + 1) {
		irqlock_release(&transition_lock);
		return;
	}

	struct scheduler_runqueue *source = &runqueues[busiest_cpu];
	struct scheduler_runqueue *destination = &runqueues[least_cpu];
	uint32_t lower_cpu =
		busiest_cpu < least_cpu ? busiest_cpu : least_cpu;
	uint32_t upper_cpu =
		busiest_cpu < least_cpu ? least_cpu : busiest_cpu;
	struct scheduler_runqueue *lower = &runqueues[lower_cpu];
	struct scheduler_runqueue *upper = &runqueues[upper_cpu];
	if (!scheduler_runqueue_lock(lower)) {
		irqlock_release(&transition_lock);
		return;
	}
	if (!scheduler_runqueue_lock(upper)) {
		scheduler_runqueue_unlock(lower);
		irqlock_release(&transition_lock);
		return;
	}
	struct process_thread *thread =
		source->count ? scheduler_heap_pop(source) : NULL;
	if (thread) {
		thread_state_t state =
			__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE);
		if (thread->idle || state != THREAD_STATE_READY ||
			thread == scheduler_runqueue_current(source) ||
			thread == scheduler_runqueue_current(destination) ||
			!(__atomic_load_n(&thread->cpu_affinity,
							  __ATOMIC_ACQUIRE) &
			  scheduler_affinity_mask(least_cpu))) {
			scheduler_heap_push(source, thread);
			thread->on_rq = true;
			scheduler_runqueue_unlock(upper);
			scheduler_runqueue_unlock(lower);
			irqlock_release(&transition_lock);
			return;
		}
		thread->cpu = least_cpu;
		__atomic_store_n(&thread->on_rq, false, __ATOMIC_RELEASE);
		uint64_t destination_vruntime =
			destination->minimum_vruntime;
		if (thread->vruntime < destination_vruntime)
			thread->vruntime = destination_vruntime;
		scheduler_update_deadline(thread);
		scheduler_heap_push(destination, thread);
		__atomic_store_n(&thread->on_rq, true, __ATOMIC_RELEASE);
		scheduler_update_minimum_vruntime(source);
		scheduler_update_minimum_vruntime(destination);
		__atomic_store_n(&destination->preempt_pending, true,
						 __ATOMIC_RELEASE);
	}
	scheduler_runqueue_unlock(upper);
	scheduler_runqueue_unlock(lower);
	irqlock_release(&transition_lock);
	if (thread && thread->cpu == least_cpu)
		scheduler_wake_cpu(least_cpu);
}

void scheduler_wake_cpu(uint32_t cpu)
{
	extern struct madt_lapic *lapics[];
	extern size_t lapic_count;

	if (cpu >= lapic_count)
		return;
	uint8_t lapic_id =
		lapics[cpu] ? lapics[cpu]->id : (uint8_t)cpu;
	lapic_write(0x310, (uint32_t)lapic_id << 24);
	lapic_write(0x300, 0xfe);
}

void scheduler_idle_loop(void)
{
	for (;;) {
		if (scheduler_preempt_pending(cpu_get_current_id()))
			scheduler_schedule();
		__asm__ volatile("hlt");
	}
}

static void scheduler_timer_update(void)
{
	uint32_t cpu = cpu_get_current_id();
	if (cpu >= scheduler_cpu_count())
		return;

	uint64_t now = scheduler_now_ns();
	uint64_t deadline = UINT64_MAX;
	struct scheduler_runqueue *runqueue = &runqueues[cpu];
	if (scheduler_runqueue_lock(runqueue)) {
		struct process_thread *current =
			scheduler_runqueue_current(runqueue);
		if (current && !current->idle &&
			current->state == THREAD_STATE_RUNNING &&
			current->slice_deadline_ns)
			deadline = current->slice_deadline_ns;
		scheduler_runqueue_unlock(runqueue);
	}

	spinlock_acquire(&sleep_queue_lock);
	if (sleep_queue && sleep_queue->sleep_deadline < deadline)
		deadline = sleep_queue->sleep_deadline;
	spinlock_release(&sleep_queue_lock);

	if (deadline == UINT64_MAX) {
		apic_timer_stop();
		return;
	}
	apic_timer_arm_ns(deadline > now ? deadline - now : 1);
}

void scheduler_reschedule_request(void)
{
	uint32_t cpu = cpu_get_current_id();
	if (cpu >= CONFIG_CPU_MAX_COUNT)
		return;
	struct scheduler_runqueue *runqueue = &runqueues[cpu];
	if (!scheduler_runqueue_lock(runqueue))
		return;
	__atomic_store_n(&runqueue->preempt_pending, true, __ATOMIC_RELEASE);
	scheduler_runqueue_unlock(runqueue);
}

void scheduler_preemption_disable(void)
{
	uint32_t cpu = cpu_get_current_id();
	if (cpu < CONFIG_CPU_MAX_COUNT)
		preemption_enabled[cpu] = false;
}

void scheduler_preemption_enable(void)
{
	uint32_t cpu = cpu_get_current_id();
	if (cpu < CONFIG_CPU_MAX_COUNT)
		preemption_enabled[cpu] = true;
}

bool scheduler_preemption_enabled(void)
{
	uint32_t cpu = cpu_get_current_id();
	return cpu < CONFIG_CPU_MAX_COUNT
			   ? preemption_enabled[cpu]
			   : false;
}

static struct process_thread *scheduler_pick_next_internal(uint32_t cpu)
{
	if (cpu >= CONFIG_CPU_MAX_COUNT)
		return NULL;

	struct scheduler_runqueue *runqueue = &runqueues[cpu];
	if (!scheduler_runqueue_lock(runqueue))
		return NULL;
	runqueues[cpu].lock_owner = cpu;
	struct process_thread *next = NULL;
	uint64_t average_vruntime =
		scheduler_average_vruntime(runqueue);
	for (size_t i = 0; i < runqueue->count; i++) {
		struct process_thread *candidate = runqueue->heap[i];
		if (!scheduler_thread_eligible(runqueue, candidate,
									   average_vruntime))
			continue;
		if (!next ||
			scheduler_deadline_before(candidate, next))
			next = candidate;
	}
	if (next)
		scheduler_heap_remove(runqueue, next);
	if (next) {
		next->needs_reschedule = false;
		__atomic_store_n(&next->on_rq, false, __ATOMIC_RELEASE);
		__atomic_store_n(&next->runnable, true, __ATOMIC_RELEASE);
		__atomic_store_n(&next->state, THREAD_STATE_RUNNING,
						 __ATOMIC_RELEASE);
		next->run_start_ns = scheduler_now_ns();
		scheduler_update_deadline(next);
		next->slice_deadline_ns =
			next->run_start_ns > UINT64_MAX - next->time_slice_ns
				? UINT64_MAX
				: next->run_start_ns + next->time_slice_ns;
		__atomic_store_n(&runqueue->preempt_pending, false,
						 __ATOMIC_RELEASE);
		__atomic_store_n(&runqueue->current, next, __ATOMIC_RELEASE);
		runqueue->average_vruntime =
			scheduler_average_vruntime(runqueue);
		scheduler_update_minimum_vruntime(runqueue);

		__atomic_add_fetch(&scheduler_stats.schedule_count, 1,
						   __ATOMIC_RELAXED);
	}
	runqueues[cpu].lock_owner = UINT32_MAX;
	scheduler_runqueue_unlock(runqueue);
	return next;
}

struct process_thread *scheduler_pick_next(uint32_t cpu)
{
	irqlock_acquire(&transition_lock);
	struct process_thread *next = scheduler_pick_next_internal(cpu);
	irqlock_release(&transition_lock);
	return next;
}

struct process_thread *scheduler_peek_next(uint32_t cpu)
{
	if (cpu >= CONFIG_CPU_MAX_COUNT)
		return NULL;
	struct scheduler_runqueue *runqueue = &runqueues[cpu];
	if (!scheduler_runqueue_lock(runqueue))
		return NULL;
	struct process_thread *next =
		runqueue->count ? runqueue->heap[0] : NULL;
	scheduler_runqueue_unlock(runqueue);
	return next;
}

struct process_thread *scheduler_current(uint32_t cpu)
{
	if (cpu >= CONFIG_CPU_MAX_COUNT)
		return NULL;
	return scheduler_runqueue_current(&runqueues[cpu]);
}

bool scheduler_thread_is_current(const struct process_thread *thread)
{
	if (!thread)
		return false;
	irqlock_acquire(&transition_lock);
	bool current = false;
	for (uint32_t cpu = 0; cpu < scheduler_cpu_count(); cpu++) {
		if (scheduler_runqueue_current(&runqueues[cpu]) == thread) {
			current = true;
			break;
		}
	}
	irqlock_release(&transition_lock);
	return current;
}

bool scheduler_thread_is_detached(const struct process_thread *thread)
{
	if (!thread)
		return true;
	irqlock_acquire(&transition_lock);
	bool detached = true;
	for (uint32_t cpu = 0; cpu < scheduler_cpu_count(); cpu++) {
		struct scheduler_runqueue *runqueue = &runqueues[cpu];
		if (!scheduler_runqueue_lock(runqueue)) {
			detached = false;
			break;
		}
		if (scheduler_runqueue_current(runqueue) == thread)
			detached = false;
		for (size_t i = 0; detached && i < runqueue->count; i++)
			if (runqueue->heap[i] == thread)
				detached = false;
		scheduler_runqueue_unlock(runqueue);
		if (!detached)
			break;
	}
	if (detached) {
		spinlock_acquire(&sleep_queue_lock);
		detached = thread->sleep_deadline == 0 &&
				   thread->sleep_prev == NULL &&
				   thread->sleep_next == NULL;
		spinlock_release(&sleep_queue_lock);
	}
	irqlock_release(&transition_lock);
	return detached;
}

void scheduler_set_current(uint32_t cpu,
						   struct process_thread *thread)
{
	if (cpu >= CONFIG_CPU_MAX_COUNT)
		return;
	__atomic_store_n(&runqueues[cpu].current, thread, __ATOMIC_RELEASE);
}

bool scheduler_preempt_pending(uint32_t cpu)
{
	if (cpu >= CONFIG_CPU_MAX_COUNT)
		return false;
	struct process_thread *current =
		scheduler_runqueue_current(&runqueues[cpu]);
	return __atomic_load_n(&runqueues[cpu].preempt_pending,
						   __ATOMIC_ACQUIRE) ||
		   (current && __atomic_load_n(&current->needs_reschedule,
									   __ATOMIC_ACQUIRE));
}

struct scheduler_stats scheduler_get_stats(void)
{
	struct scheduler_stats copy = {
		.enqueue_count =
			__atomic_load_n(&scheduler_stats.enqueue_count,
							__ATOMIC_RELAXED),
		.dequeue_count =
			__atomic_load_n(&scheduler_stats.dequeue_count,
							__ATOMIC_RELAXED),
		.sleep_count =
			__atomic_load_n(&scheduler_stats.sleep_count,
							__ATOMIC_RELAXED),
		.wake_count =
			__atomic_load_n(&scheduler_stats.wake_count,
							__ATOMIC_RELAXED),
		.yield_count =
			__atomic_load_n(&scheduler_stats.yield_count,
							__ATOMIC_RELAXED),
		.preempt_count =
			__atomic_load_n(&scheduler_stats.preempt_count,
							__ATOMIC_RELAXED),
		.schedule_count =
			__atomic_load_n(&scheduler_stats.schedule_count,
							__ATOMIC_RELAXED),
	};
	return copy;
}

struct scheduler_stress_stats scheduler_stress_test(uint32_t iterations)
{
	struct scheduler_stress_stats result = { 0 };
	struct process *init = process_manager_init_process();
	if (!init)
		return result;

	uint32_t active_cpus = scheduler_cpu_count();
	if (active_cpus == 0)
		active_cpus = 1;

	const uint32_t thread_count = active_cpus * 8;
	struct process_thread *threads[CONFIG_CPU_MAX_COUNT * 8];
	memset(threads, 0, sizeof(threads));

	for (uint32_t i = 0; i < thread_count; i++) {
		struct process *process =
			process_create_kernel_thread(init, "sched-stress",
										 (uintptr_t)scheduler_stress_kernel_thread,
										 i);
		if (!process || !process->main_thread) {
			result.failures++;
			continue;
		}

		struct process_thread *thread = process->main_thread;
		thread->cpu = 0;
		thread->cpu_affinity =
			UINT64_C(1);
		thread->weight =
			256U + (i % 8U) * 256U;
		thread->idle = false;
		threads[i] = thread;
		result.enqueues += scheduler_thread_add(thread) ? 1 : 0;
	}

	for (uint32_t iteration = 0; iteration < iterations; iteration++) {
		result.iterations++;
		uint32_t index = iteration % thread_count;
		struct process_thread *thread =
			threads[index];
		if (!thread) {
			result.failures++;
			continue;
		}

		if (iteration & 1U) {
			scheduler_trace("sleep", thread, thread->cpu);
			if (scheduler_thread_sleep(thread, 0))
				result.sleeps++;
			if (thread->on_rq)
				result.failures++;
			scheduler_trace("wake", thread, thread->cpu);
			if (scheduler_thread_wake(thread))
				result.wakes++;
			if (!thread->on_rq)
				result.failures++;
		} else {
			scheduler_trace("yield", thread, thread->cpu);
			if (!scheduler_thread_yield(thread))
				result.failures++;
			if (!thread->on_rq)
				result.failures++;
		}

		if ((iteration & 7U) == 0) {
			scheduler_balance();
			result.balances++;
		}

		scheduler_tick(scheduler_now_ns());
		result.preemptions +=
			scheduler_preempt_pending(thread->cpu) ? 1 : 0;
	}

	for (uint32_t i = 0; i < thread_count; i++) {
		struct process_thread *thread = threads[i];
		if (!thread)
			continue;
		result.dequeues += scheduler_thread_remove(thread) ? 1 : 0;
		process_exit(thread->process, 0);
	}

	result.failures += scheduler_validate_invariants() ? 0 : 1;

	return result;
}

bool scheduler_validate_invariants(void)
{
	struct scheduler_invariants invariants =
		scheduler_get_invariants();
	return invariants.affinity_violations == 0 &&
		   invariants.invalid_current_entries == 0 &&
		   invariants.duplicate_runnable_entries == 0 &&
		   invariants.runqueue_entries == invariants.runnable;
}

void scheduler_debug_invariants(void)
{
	struct scheduler_invariants invariants =
		scheduler_get_invariants();
	info("sched-invariants: runnable=%llu running=%llu blocked=%llu "
		 "sleeping=%llu exited=%llu rq_entries=%llu sleep_entries=%llu "
		 "affinity_violations=%llu invalid_current=%llu duplicate=%llu\n",
		 (unsigned long long)invariants.runnable,
		 (unsigned long long)invariants.running,
		 (unsigned long long)invariants.blocked,
		 (unsigned long long)invariants.sleeping,
		 (unsigned long long)invariants.exited,
		 (unsigned long long)invariants.runqueue_entries,
		 (unsigned long long)invariants.sleep_queue_entries,
		 (unsigned long long)invariants.affinity_violations,
		 (unsigned long long)invariants.invalid_current_entries,
		 (unsigned long long)invariants.duplicate_runnable_entries);
}

void scheduler_debug_thread(const struct process_thread *thread,
							uint32_t cpu)
{
	if (!thread)
		return;
	debug("sched: cpu%u process=%u thread=%u name=%s state=%u "
		  "weight=%u vruntime=%llu deadline=%llu lag=%lld "
		  "slice=%llu rq=%u runnable=%u\n",
		  cpu, thread->process ? thread->process->pid : 0,
		  thread->tid,
		  thread->process ? thread->process->name : "<none>",
		  (unsigned int)thread->state, thread->weight,
		  (unsigned long long)thread->vruntime,
		  (unsigned long long)thread->deadline,
		  (long long)thread->lag,
		  (unsigned long long)thread->time_slice_ns,
		  thread->on_rq, thread->runnable);
}

void scheduler_debug_dump(void)
{
	struct scheduler_stats stats = scheduler_get_stats();
	info("sched: enqueues=%llu dequeues=%llu sleeps=%llu wakes=%llu "
		 "yields=%llu preempts=%llu schedules=%llu\n",
		 (unsigned long long)stats.enqueue_count,
		 (unsigned long long)stats.dequeue_count,
		 (unsigned long long)stats.sleep_count,
		 (unsigned long long)stats.wake_count,
		 (unsigned long long)stats.yield_count,
		 (unsigned long long)stats.preempt_count,
		 (unsigned long long)stats.schedule_count);

	uint32_t active_cpus = scheduler_cpu_count();
	for (uint32_t cpu = 0; cpu < active_cpus; cpu++) {
		struct scheduler_runqueue *runqueue = &runqueues[cpu];
		if (!scheduler_runqueue_lock(runqueue))
			continue;
		runqueues[cpu].lock_owner = cpu;
		struct process_thread *current =
			scheduler_runqueue_current(runqueue);
		debug("sched: cpu%u runnable=%zu current=%u min_vruntime=%llu "
			  "avg_vruntime=%llu preempt=%u\n",
			  cpu, runqueue->count,
			  current ? current->tid : 0,
			  (unsigned long long)runqueue->minimum_vruntime,
			  (unsigned long long)runqueue->average_vruntime,
			  __atomic_load_n(&runqueue->preempt_pending,
							  __ATOMIC_ACQUIRE));
		runqueues[cpu].lock_owner = UINT32_MAX;
		scheduler_runqueue_unlock(runqueue);
		scheduler_debug_thread(current, cpu);
	}
}

