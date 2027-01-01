/*********************************************************************************/
/* Module Name:  scheduler.h */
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

#ifndef _SYS_SCHEDULER_H
#define _SYS_SCHEDULER_H

#include <sys/process.h>
#include <stdbool.h>
#include <stdint.h>

#define SCHEDULER_DEFAULT_WEIGHT 1024
#define SCHEDULER_MAX_WEIGHT 1048576U
#define SCHEDULER_BASE_SLICE_NS 1000000ULL
#define SCHEDULER_MIN_SLICE_NS 100000ULL
#define SCHEDULER_MAX_SLICE_NS 8000000ULL

struct interrupt_frame;

struct scheduler_stats {
	uint64_t enqueue_count;
	uint64_t dequeue_count;
	uint64_t sleep_count;
	uint64_t wake_count;
	uint64_t yield_count;
	uint64_t preempt_count;
	uint64_t schedule_count;
};

struct scheduler_invariants {
	uint64_t runnable;
	uint64_t blocked;
	uint64_t sleeping;
	uint64_t exited;
	uint64_t running;
	uint64_t runqueue_entries;
	uint64_t affinity_violations;
	uint64_t duplicate_runnable_entries;
	uint64_t invalid_current_entries;
	uint64_t sleep_queue_entries;
};

struct scheduler_stress_stats {
	uint64_t iterations;
	uint64_t enqueues;
	uint64_t dequeues;
	uint64_t sleeps;
	uint64_t wakes;
	uint64_t balances;
	uint64_t preemptions;
	uint64_t failures;
};

void scheduler_init(void);
bool scheduler_ready(void);
bool scheduler_thread_add(struct process_thread *thread);
bool scheduler_thread_remove(struct process_thread *thread);
bool scheduler_thread_sleep(struct process_thread *thread,
							uint64_t wakeup_ns);
bool scheduler_thread_wake(struct process_thread *thread);
bool scheduler_thread_yield(struct process_thread *thread);
void scheduler_tick(uint64_t now_ns);
void scheduler_reschedule_request(void);
void scheduler_preemption_disable(void);
void scheduler_preemption_enable(void);
bool scheduler_preemption_enabled(void);
struct process_thread *scheduler_pick_next(uint32_t cpu);
struct process_thread *scheduler_current(uint32_t cpu);
bool scheduler_thread_is_current(const struct process_thread *thread);
bool scheduler_thread_is_detached(const struct process_thread *thread);
void scheduler_set_current(uint32_t cpu,
						   struct process_thread *thread);
bool scheduler_preempt_pending(uint32_t cpu);
bool scheduler_thread_state_transition(struct process_thread *thread,
									   thread_state_t expected,
									   thread_state_t next);
struct scheduler_stats scheduler_get_stats(void);
struct scheduler_invariants scheduler_get_invariants(void);
bool scheduler_validate_invariants(void);
void scheduler_note_syscall(struct process_thread *thread);
void scheduler_schedule(void);
void scheduler_yield(void);
bool scheduler_block_current(uint64_t wakeup_ns);
void scheduler_balance(void);
void scheduler_wake_cpu(uint32_t cpu);
bool scheduler_set_affinity(struct process_thread *thread,
							uint64_t affinity);
uint64_t scheduler_cpu_affinity(struct process_thread *thread);
uint32_t scheduler_cpu_load(uint32_t cpu);
void scheduler_idle_loop(void);
void scheduler_irq_preempt(struct interrupt_frame *frame);
void scheduler_debug_dump(void);
void scheduler_debug_thread(const struct process_thread *thread,
							uint32_t cpu);
void scheduler_debug_invariants(void);
struct process_thread *scheduler_peek_next(uint32_t cpu);
uint32_t scheduler_cpu_count(void);
struct scheduler_stress_stats scheduler_stress_test(uint32_t iterations);

#endif /* _SYS_SCHEDULER_H */
