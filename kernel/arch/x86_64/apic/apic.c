/*********************************************************************************/
/* Module Name:  apic.c */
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

#include <arch/apic/apic.h>
#include <arch/cpu/cpu.h>
#include <mm/vmm.h>
#include <acpi/madt.h>
#include <aurix.h>
#include <sys/scheduler.h>
#include <time/time.h>
#include <acpi/hpet.h>
#include <stdint.h>
#include <stdbool.h>

#define IOREGSEL 0x00
#define IOWIN 0x10

extern uintptr_t lapic_base;

extern struct madt_lapic *lapics[];
extern struct madt_ioapic *ioapics[];

extern size_t lapic_count;
extern size_t ioapic_count;

extern struct madt_iso *isos[16];
extern size_t iso_count;

extern struct madt_lapic_nmi *nmis[224];
extern size_t nmi_count;

static volatile uint32_t timer_ticks_per_second[CONFIG_CPU_MAX_COUNT];

uint64_t apic_msr_read(uint64_t offset)
{
	return rdmsr(APIC_BASE_MSR + offset);
}

void apic_msr_write(uint64_t offset, uint64_t val)
{
	wrmsr(APIC_BASE_MSR + offset, val);
}

uint32_t ioapic_read(uintptr_t base, uint8_t regoff)
{
	*(volatile uint32_t *)(base + IOREGSEL) = regoff;
	return *(volatile uint32_t *)(base + IOWIN);
}

void ioapic_write(uintptr_t base, uint8_t regoff, uint32_t data)
{
	*(volatile uint32_t *)(base + IOREGSEL) = regoff;
	*(volatile uint32_t *)(base + IOWIN) = data;
}

uint32_t lapic_read(uint16_t reg)
{
	return *(volatile uint32_t *)(lapic_base + reg);
}

void lapic_write(uint16_t reg, uint32_t val)
{
	*(volatile uint32_t *)(lapic_base + reg) = val;
}

void apic_send_eoi()
{
	lapic_write(APIC_EOI, 0);
}

bool ioapic_write_red(uint32_t irq, uint8_t vec, uint8_t delivery_mode,
					  uint8_t polarity, uint8_t trigger_mode,
					  uint8_t lapic_id, bool masked)
{
	union ioapic_redirect_entry redent = { 0 };
	redent.vec = vec;
	redent.delivery_mode = delivery_mode;
	redent.destination_mode = IOAPIC_LOGICAL_DESTINATION;
	redent.delivery_status = 0;
	redent.pin_polarity = polarity;
	redent.remote_irr = 0;
	redent.trigger_mode = trigger_mode;
	redent.mask = masked;
	redent.reserved = 0;
	redent.dest = lapic_id;

	uint32_t gsi = irq;
	size_t i;
	for (i = 0; i < iso_count; i++) {
		if ((vec - 32) == isos[i]->src) {
			gsi = isos[i]->gsi;

			if (isos[i]->flags & 2) {
				redent.pin_polarity = IOAPIC_ACTIVE_LO;
			}
			if (isos[i]->flags & 8) {
				redent.trigger_mode = IOAPIC_TRIGGER_LEVEL;
			}
			break;
		}
	}

	bool found = false;
	for (i = 0; i < ioapic_count; i++) {
		uint32_t max_redirection =
			(ioapic_read(PHYS_TO_VIRT(ioapics[i]->addr), IOAPICVER) >> 16) &
			0xFF;
		if (ioapics[i]->gsi_base <= gsi &&
			(uint64_t)gsi <
				(uint64_t)ioapics[i]->gsi_base + max_redirection + 1) {
			found = true;
			break;
		}
	}

	if (!found) {
		error("Couldn't find IOAPIC for GSI %u\n", gsi);
		return false;
	}

	uint32_t pin = gsi - ioapics[i]->gsi_base;

	ioapic_write(PHYS_TO_VIRT(ioapics[i]->addr), IOAPICREDTBLL(pin),
				 redent.bytes.low);
	ioapic_write(PHYS_TO_VIRT(ioapics[i]->addr), IOAPICREDTBLH(pin),
				 redent.bytes.high);

	trace("Set IOAPIC redirection entry for vector %u, gsi %u (0x%lx%lx)\n",
		  vec, gsi, redent.bytes.high, redent.bytes.low);
	return true;
}

void apic_cpu_init(uint8_t cpu_id)
{
	uint64_t lapicMsr = rdmsr(0x1b);
	wrmsr(0x1b, (lapicMsr | 0x800) & ~0x100);

	lapic_write(APIC_SPURIOUS_IVR, lapic_read(APIC_SPURIOUS_IVR) | 0x100);

	lapic_write(0xE0, 0xFFFFFFFF);
	uint8_t lid = (cpu_id < 8) ? (uint8_t)(1u << cpu_id) : 1;
	lapic_write(0xD0, (uint32_t)lid << 24);

	lapic_write(0x320, 0x10000);
	lapic_write(0x330, (1 << 16));
	lapic_write(0x340, (1 << 16));
	lapic_write(0x350, (1 << 16));
	lapic_write(0x360, (1 << 16));
	lapic_write(0x370, (1 << 16));

	lapic_write(0x80, 0);
}

void apic_timer_handler(void)
{
	scheduler_tick(get_ns());
}

void apic_timer_init(uint32_t hz)
{
	if (!hz)
		hz = 100;
	uint32_t cpu = cpu_get_current_id();
	if (cpu >= CONFIG_CPU_MAX_COUNT)
		return;

	if (!timer_ticks_per_second[cpu])
		apic_timer_calibrate(hz);

	lapic_write(APIC_TIMER_DIVIDE, 3);
	lapic_write(APIC_TIMER_LVT, APIC_TIMER_VECTOR | APIC_TIMER_MASKED);
	debug("LAPIC timer initialized at %uHz on cpu%u\n",
		  hz, cpu_get_current()->id);
	apic_timer_arm_ns(10000000ULL);
}

void apic_timer_arm_ns(uint64_t ns)
{
	uint32_t cpu = cpu_get_current_id();
	if (cpu >= CONFIG_CPU_MAX_COUNT || !timer_ticks_per_second[cpu]) {
		return;
	}

	uint64_t rate = timer_ticks_per_second[cpu];
	uint64_t max_ns =
		((uint64_t)UINT32_MAX * 1000000000ULL) / rate;
	if (ns > max_ns)
		ns = max_ns;
	uint64_t ticks = (ns / 1000000000ULL) * rate +
					 ((ns % 1000000000ULL) * rate) /
						 1000000000ULL;
	if (ticks == 0)
		ticks = 1;
	if (ticks > UINT32_MAX)
		ticks = UINT32_MAX;
	lapic_write(APIC_TIMER_DIVIDE, 3);
	lapic_write(APIC_TIMER_LVT, APIC_TIMER_VECTOR);
	lapic_write(APIC_TIMER_INITIAL_COUNT, (uint32_t)ticks);
}

void apic_timer_stop(void)
{
	lapic_write(APIC_TIMER_LVT, APIC_TIMER_VECTOR | APIC_TIMER_MASKED);
	lapic_write(APIC_TIMER_INITIAL_COUNT, 0);
}

void apic_timer_calibrate(uint32_t hz)
{
	if (!hz)
		hz = 100;

	uint32_t calibration_ticks =
		0xFFFFFFFFU;
	lapic_write(APIC_TIMER_DIVIDE, 3);
	lapic_write(APIC_TIMER_INITIAL_COUNT, calibration_ticks);

	uint64_t start = hpet_get_ns();
	hpet_nsleep(10000000);
	uint64_t elapsed_ns = hpet_get_ns() - start;

	uint32_t remaining =
		lapic_read(APIC_TIMER_CURRENT_COUNT);
	uint32_t elapsed_ticks =
		calibration_ticks - remaining;

	if (elapsed_ticks == 0 || elapsed_ns == 0) {
		uint32_t cpu = cpu_get_current_id();
		if (cpu < CONFIG_CPU_MAX_COUNT)
			timer_ticks_per_second[cpu] = 1000000;
		return;
	}

	uint64_t ticks_per_second =
		(uint64_t)elapsed_ticks * 1000000000ULL / elapsed_ns;
	uint32_t cpu = cpu_get_current_id();
	if (cpu < CONFIG_CPU_MAX_COUNT)
		timer_ticks_per_second[cpu] =
			ticks_per_second > UINT32_MAX
				? UINT32_MAX
				: (uint32_t)ticks_per_second;
	debug("LAPIC timer calibration: %u ticks/s\n",
		  cpu < CONFIG_CPU_MAX_COUNT
			  ? timer_ticks_per_second[cpu]
			  : 0);
}

void apic_init()
{
	// initialize lapic
	map_page(NULL, PHYS_TO_VIRT(lapic_base), lapic_base,
			 VMM_PRESENT | VMM_WRITABLE | VMM_WRITETHROUGH | VMM_CACHE_DISABLE);
	lapic_base = PHYS_TO_VIRT(lapic_base);

	apic_cpu_init(cpu_get_current()->id);

	// initialize ioapic
	for (size_t i = 0; i < ioapic_count; i++) {
		trace("Mapping I/O APIC #%u (0x%llx -> 0x%llx)...\n", i,
			  ioapics[i]->addr, PHYS_TO_VIRT(ioapics[i]->addr));
		map_page(NULL, PHYS_TO_VIRT(ioapics[i]->addr), ioapics[i]->addr,
				 VMM_PRESENT | VMM_WRITABLE | VMM_WRITETHROUGH |
					 VMM_CACHE_DISABLE);

		// mask interrupts
		uint8_t maxreds =
			(ioapic_read(PHYS_TO_VIRT(ioapics[i]->addr), IOAPICVER) >> 16) &
			0xFF;
		debug("Initializing %u masked interrupts for I/O APIC #%u...\n",
			  (unsigned)maxreds + 1U, (unsigned)i);

		for (int n = 0; n <= maxreds; n++) {
			ioapic_write(PHYS_TO_VIRT(ioapics[i]->addr), IOAPICREDTBLL(n),
						 (1 << 16));
			ioapic_write(PHYS_TO_VIRT(ioapics[i]->addr), IOAPICREDTBLH(n), 0);
		}
	}

	// enable apic
	lapic_write(APIC_SPURIOUS_IVR, lapic_read(APIC_SPURIOUS_IVR) | 0x100);
	debug("Enabled APIC\n");
}
