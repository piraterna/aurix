/*********************************************************************************/
/* Module Name:  irq_api.c */
/* Project:      AurixOS */
/*                                                                               */
/* Copyright (c) 2024-2026 Jozef Nagy */
/*                                                                               */
/* This source is subject to the MIT License. */
/* See License.txt in the root of this repository. */
/* All other rights reserved. */
/*********************************************************************************/

#include <aurix/axapi.h>

#if defined(__x86_64__)
#include <arch/cpu/irq.h>

int ax_irq_register(uint8_t irq, aurix_irq_handler_t handler, void *context)
{
	return irq_install(irq, handler, context) ? 0 : -1;
}

int ax_irq_unregister(uint8_t irq, aurix_irq_handler_t handler, void *context)
{
	return irq_remove(irq, handler, context) ? 0 : -1;
}
#else
int ax_irq_register(uint8_t irq, aurix_irq_handler_t handler, void *context)
{
	(void)irq;
	(void)handler;
	(void)context;
	return -1;
}

int ax_irq_unregister(uint8_t irq, aurix_irq_handler_t handler, void *context)
{
	(void)irq;
	(void)handler;
	(void)context;
	return -1;
}
#endif
