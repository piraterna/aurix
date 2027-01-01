#include <aurix/axapi.h>
#include <sys/process.h>
#include <sys/scheduler.h>

int make_child(void (*entry)(void))
{
	if (!entry || !scheduler_ready())
		return -1;

	struct process *parent = process_manager_init_process();
	struct process *child = process_create_kernel_thread(
		parent, "kernel-child", (uintptr_t)entry, 0);
	if (!child || !child->main_thread)
		return -1;

	return scheduler_thread_add(child->main_thread) ? 0 : -1;
}

void sched_yield(void)
{
	scheduler_yield();
}

#if defined(__x86_64__)
uint8_t ax_inb(uint16_t port)
{
	uint8_t value;
	__asm__ volatile("inb %w1, %0" : "=a"(value) : "Nd"(port));
	return value;
}

void ax_outb(uint16_t port, uint8_t value)
{
	__asm__ volatile("outb %0, %w1" : : "a"(value), "Nd"(port));
}

uint16_t ax_inw(uint16_t port)
{
	uint16_t value;
	__asm__ volatile("inw %w1, %0" : "=a"(value) : "Nd"(port));
	return value;
}

void ax_outw(uint16_t port, uint16_t value)
{
	__asm__ volatile("outw %0, %w1" : : "a"(value), "Nd"(port));
}

uint32_t ax_indw(uint16_t port)
{
	uint32_t value;
	__asm__ volatile("inl %w1, %0" : "=a"(value) : "Nd"(port));
	return value;
}

void ax_outdw(uint16_t port, uint32_t value)
{
	__asm__ volatile("outl %0, %w1" : : "a"(value), "Nd"(port));
}

void ax_io_wait(void)
{
	__asm__ volatile("outb %%al, $0x80" : : "a"(0));
}
#endif
