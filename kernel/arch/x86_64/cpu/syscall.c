/*********************************************************************************/
/* Module Name:  syscall.c */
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

#include <arch/cpu/cpu.h>
#include <arch/cpu/syscall.h>
#include <sys/process.h>
#include <sys/scheduler.h>
#include <debug/uart.h>
#include <time/time.h>

#include <stdint.h>

#define MSR_EFER 0xc0000080
#define MSR_STAR 0xc0000081
#define MSR_LSTAR 0xc0000082
#define MSR_FMASK 0xc0000084
#define EFER_SCE (1ULL << 0)

extern void x86_64_syscall_entry(void);

void x86_64_syscall_init(void)
{
	uint64_t efer = rdmsr(MSR_EFER);
	wrmsr(MSR_EFER, efer | EFER_SCE);

	uint64_t star =
		((uint64_t)0x10 << 48) |
		((uint64_t)0x08 << 32);
	wrmsr(MSR_STAR, star);
	wrmsr(MSR_LSTAR, (uint64_t)x86_64_syscall_entry);
	wrmsr(MSR_FMASK, 0x47700);
}

int64_t x86_64_syscall_dispatch(uint64_t id, uint64_t a1, uint64_t a2,
								uint64_t a3, uint64_t a4, uint64_t a5,
								uint64_t a6)
{
	(void)a4;
	(void)a5;
	(void)a6;
	struct process_thread *thread =
		scheduler_current(cpu_get_current_id());
	scheduler_note_syscall(thread);
	switch (id) {
	case 0:
		process_thread_exit_current((uint32_t)a1);
		__asm__ volatile("sti");
		for (;;) {
			__asm__ volatile("hlt");
		}
	case 3: {
		const char *buffer = (const char *)(uintptr_t)a2;
		uint64_t count = a3;
		if (!buffer || count > 4096)
			return -1;
		for (uint64_t i = 0; i < count; i++)
			serial_send(buffer[i]);
		return (int64_t)count;
	}
	case 50:
		scheduler_block_current(
			get_ms() * 1000000ULL + a1 * 1000000ULL);
		return 0;
	default:
		return -1;
	}
}
