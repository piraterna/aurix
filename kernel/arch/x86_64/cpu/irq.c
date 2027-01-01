/*********************************************************************************/
/* Module Name:  irq.c */
/* Project:      AurixOS */
/*                                                                               */
/* Copyright (c) 2024-2026 Jozef Nagy */
/*                                                                               */
/* This source is subject to the MIT License. */
/* See License.txt in the root of this repository. */
/* All other rights reserved. */
/*********************************************************************************/

#include <arch/apic/apic.h>
#include <arch/cpu/cpu.h>
#include <arch/cpu/irq.h>
#include <aurix.h>
#include <mm/heap.h>

#include <stdbool.h>
#include <stdint.h>

#define IRQ_LINE_COUNT 16

static struct irq_handler *irq_handlers[IRQ_LINE_COUNT];
static uint32_t irq_active_handlers[IRQ_LINE_COUNT];
static spinlock_t irq_handler_lock;

static uint8_t irq_destination(void)
{
	uint8_t cpu_id = cpu_get_current()->id;
	return cpu_id < 8 ? (uint8_t)(1U << cpu_id) : 0xFF;
}

bool irq_install(uint8_t irq, irq_callback callback, void *ctx)
{
	if (irq >= IRQ_LINE_COUNT || !callback)
		return false;

	struct irq_handler *handler =
		(struct irq_handler *)kmalloc(sizeof(*handler));
	if (!handler)
		return false;
	handler->ctx = ctx;
	handler->callback = callback;
	handler->next = NULL;

	spinlock_acquire(&irq_handler_lock);
	struct irq_handler *head =
		__atomic_load_n(&irq_handlers[irq], __ATOMIC_ACQUIRE);
	for (struct irq_handler *entry = head; entry;
		 entry = __atomic_load_n(&entry->next, __ATOMIC_ACQUIRE)) {
		if (entry->callback == callback && entry->ctx == ctx) {
			spinlock_release(&irq_handler_lock);
			kfree(handler);
			return false;
		}
	}

	if (head) {
		struct irq_handler *tail = head;
		while (__atomic_load_n(&tail->next, __ATOMIC_ACQUIRE))
			tail = __atomic_load_n(&tail->next, __ATOMIC_ACQUIRE);
		__atomic_store_n(&tail->next, handler, __ATOMIC_RELEASE);
	} else {
		__atomic_store_n(&irq_handlers[irq], handler, __ATOMIC_RELEASE);
		if (!ioapic_write_red(irq, 0x20 + irq, IOAPIC_FIXED, 0, 0,
							  irq_destination(), false)) {
			__atomic_store_n(&irq_handlers[irq], NULL, __ATOMIC_RELEASE);
			spinlock_release(&irq_handler_lock);
			kfree(handler);
			return false;
		}
	}
	spinlock_release(&irq_handler_lock);
	debug("Installed IRQ handler %p for IRQ%u\n", callback, irq);
	return true;
}

bool irq_remove(uint8_t irq, irq_callback callback, void *ctx)
{
	/* Removal waits for in-flight callbacks; call only from thread context. */
	if (irq >= IRQ_LINE_COUNT || !callback)
		return false;

	spinlock_acquire(&irq_handler_lock);
	struct irq_handler *previous = NULL;
	struct irq_handler *handler =
		__atomic_load_n(&irq_handlers[irq], __ATOMIC_ACQUIRE);
	while (handler &&
		   (handler->callback != callback || handler->ctx != ctx)) {
		previous = handler;
		handler = __atomic_load_n(&handler->next, __ATOMIC_ACQUIRE);
	}
	if (!handler) {
		spinlock_release(&irq_handler_lock);
		return false;
	}

	struct irq_handler *next =
		__atomic_load_n(&handler->next, __ATOMIC_ACQUIRE);
	if (!previous && !next &&
		!ioapic_write_red(irq, 0x20 + irq, IOAPIC_FIXED, 0, 0,
						  irq_destination(), true)) {
		spinlock_release(&irq_handler_lock);
		return false;
	}
	if (previous)
		__atomic_store_n(&previous->next, next, __ATOMIC_RELEASE);
	else
		__atomic_store_n(&irq_handlers[irq], next, __ATOMIC_RELEASE);
	spinlock_release(&irq_handler_lock);

	while (__atomic_load_n(&irq_active_handlers[irq], __ATOMIC_ACQUIRE) != 0)
		__asm__ volatile("pause" ::: "memory");
	kfree(handler);
	return true;
}

bool irq_uninstall(uint8_t irq)
{
	if (irq >= IRQ_LINE_COUNT)
		return false;

	for (;;) {
		spinlock_acquire(&irq_handler_lock);
		struct irq_handler *handler =
			__atomic_load_n(&irq_handlers[irq], __ATOMIC_ACQUIRE);
		irq_callback callback = handler ? handler->callback : NULL;
		void *ctx = handler ? handler->ctx : NULL;
		spinlock_release(&irq_handler_lock);
		if (!handler)
			return true;
		if (!irq_remove(irq, callback, ctx))
			return false;
	}
}

void irq_dispatch(uint8_t irq)
{
	if (irq >= IRQ_LINE_COUNT) {
		debug("Unhandled IRQ%u\n", irq);
		return;
	}

	__atomic_add_fetch(&irq_active_handlers[irq], 1, __ATOMIC_ACQUIRE);
	struct irq_handler *handler =
		__atomic_load_n(&irq_handlers[irq], __ATOMIC_ACQUIRE);
	if (!handler)
		debug("Unhandled IRQ%u\n", irq);
	while (handler) {
		handler->callback(handler->ctx);
		handler = __atomic_load_n(&handler->next, __ATOMIC_ACQUIRE);
	}
	__atomic_sub_fetch(&irq_active_handlers[irq], 1, __ATOMIC_RELEASE);
}
