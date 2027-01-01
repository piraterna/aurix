/*********************************************************************************/
/* Module Name:  irq.h */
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
/* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 */
/* AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER */
/* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 */
/* OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 */
/* SOFTWARE. */
/*********************************************************************************/

#ifndef _ARCH_CPU_IRQ_H
#define _ARCH_CPU_IRQ_H

#include <aurix/hardware.h>
#include <stdbool.h>
#include <stdint.h>

typedef aurix_irq_handler_t irq_callback;

struct irq_handler {
	void *ctx;
	irq_callback callback;
	struct irq_handler *next;
};

bool irq_install(uint8_t irq, irq_callback callback, void *ctx);
bool irq_remove(uint8_t irq, irq_callback callback, void *ctx);
bool irq_uninstall(uint8_t irq);

void irq_dispatch(uint8_t irq);

#endif /* _ARCH_CPU_IRQ_H */