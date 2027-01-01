/*********************************************************************************/
/* Module Name:  paging.c */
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

#include <boot/axprot.h>
#include <arch/cpu/cpu.h>
#include <lib/align.h>
#include <mm/pmm.h>
#include <mm/vmm.h>
#include <aurix.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#define PAGE_FRAME_MASK 0x000FFFFFFFFFF000ULL
#define PML_IDX_MASK 0x1ffULL
#define PML_SHIFT_L1 12
#define PML_SHIFT_L2 21
#define PML_SHIFT_L3 30
#define PML_SHIFT_L4 39

pagetable *kernel_pm = NULL;
static spinlock_t paging_lock;

extern char _start_text[];
extern char _end_text[];
extern char _start_rodata[];
extern char _end_rodata[];
extern char _start_data[];
extern char _end_data[];

bool paging_init(void)
{
	if (kernel_pm) {
		warn("Kernel pagemap is already initialized!\n");
		return false;
	}

	uintptr_t pm_phys = (uintptr_t)palloc(1);
	if (!pm_phys) {
		error("Failed to allocate kernel pagemap!\n");
		return false;
	}

	memset((void *)PHYS_TO_VIRT(pm_phys), 0, PAGE_SIZE);
	kernel_pm = (pagetable *)pm_phys;

	if (!map_page(NULL, (uintptr_t)kernel_pm, (uintptr_t)kernel_pm,
				  VMM_PRESENT | VMM_WRITABLE)) {
		error("Failed to map kernel pagemap.\n");
		return false;
	}

	if (!boot_params->mmap || boot_params->mmap_entries == 0 ||
		boot_params->mmap_entries > 1000) {
		error("Invalid boot_params->mmap or mmap_entries: %p, %llu\n",
			  boot_params->mmap, boot_params->mmap_entries);
		return false;
	}

	uintptr_t mmap_phys = (uintptr_t)boot_params->mmap;
	if (!map_pages(NULL, mmap_phys, mmap_phys,
				   ALIGN_UP(boot_params->mmap_entries *
								sizeof(struct aurix_memmap),
							PAGE_SIZE),
				   VMM_PRESENT | VMM_WRITABLE | VMM_NX)) {
		error("Failed to map boot memory map.\n");
		return false;
	}

	for (uint32_t i = 0; i < boot_params->mmap_entries; i++) {
		struct aurix_memmap *e = &boot_params->mmap[i];
		if (e->type == AURIX_MMAP_RESERVED)
			continue;

		uint64_t flags = VMM_PRESENT;
		switch (e->type) {
		case AURIX_MMAP_USABLE:
		case AURIX_MMAP_ACPI_RECLAIMABLE:
		case AURIX_MMAP_BOOTLOADER_RECLAIMABLE:
		case AURIX_MMAP_FRAMEBUFFER:
			flags |= VMM_WRITABLE | VMM_NX;
			break;
		case AURIX_MMAP_ACPI_MAPPED_IO:
		case AURIX_MMAP_ACPI_MAPPED_IO_PORTSPACE:
		case AURIX_MMAP_ACPI_NVS:
			flags |= VMM_NX;
			break;
		default:
			break;
		}

		// map_pages(NULL, (uintptr_t)e->base, (uintptr_t)e->base,
		//   e->size, flags);
		if (!map_pages(NULL, (uintptr_t)PHYS_TO_VIRT(e->base),
					   (uintptr_t)e->base, e->size, flags)) {
			error("Failed to map physical memory region at 0x%llx.\n",
				  (unsigned long long)e->base);
			return false;
		}
	}

	uint64_t stack = ALIGN_DOWN(boot_params->stack_addr, PAGE_SIZE);
	if (!map_pages(NULL, stack, stack, 16 * 1024,
				   VMM_PRESENT | VMM_WRITABLE | VMM_NX)) {
		error("Failed to map kernel stack.\n");
		return false;
	}

	uintptr_t kvirt = 0xffffffff80000000ULL;
	uintptr_t kphys = boot_params->kernel_addr;

	debug("Mapping kernel at 0x%llx...\n", kvirt);
	uint64_t text_start = ALIGN_DOWN((uintptr_t)_start_text, PAGE_SIZE);
	uint64_t text_end = ALIGN_UP((uintptr_t)_end_text, PAGE_SIZE);
	if (!map_pages(NULL, text_start, text_start - kvirt + kphys,
				   text_end - text_start, VMM_PRESENT)) {
		error("Failed to map kernel text.\n");
		return false;
	}

	uint64_t rodata_start = ALIGN_DOWN((uintptr_t)_start_rodata, PAGE_SIZE);
	uint64_t rodata_end = ALIGN_UP((uintptr_t)_end_rodata, PAGE_SIZE);
	if (!map_pages(NULL, rodata_start, rodata_start - kvirt + kphys,
				   rodata_end - rodata_start, VMM_PRESENT | VMM_NX)) {
		error("Failed to map kernel read-only data.\n");
		return false;
	}

	uint64_t data_start = ALIGN_DOWN((uintptr_t)_start_data, PAGE_SIZE);
	uint64_t data_end = ALIGN_UP((uintptr_t)_end_data, PAGE_SIZE);
	if (!map_pages(NULL, data_start, data_start - kvirt + kphys,
				   data_end - data_start,
				   VMM_PRESENT | VMM_WRITABLE | VMM_NX)) {
		error("Failed to map kernel writable data.\n");
		return false;
	}

	unmap_page(NULL, (uintptr_t)NULL);

	boot_params->mmap = (struct aurix_memmap *)PHYS_TO_VIRT(boot_params->mmap);
	/* Module pointers arrive as physical addresses from the bootloader. */
	if (boot_params->modules) {
		struct aurix_module *modules =
			(struct aurix_module *)PHYS_TO_VIRT(boot_params->modules);
		boot_params->modules = modules;
		for (uint32_t i = 0; i < boot_params->module_count; i++)
			if (modules[i].addr)
				modules[i].addr =
					(uint8_t *)PHYS_TO_VIRT(modules[i].addr);
	}
	boot_params = (struct aurix_parameters *)PHYS_TO_VIRT(boot_params);

	write_cr3((uint64_t)kernel_pm);
	// Activate embedded free-list nodes only after the HHDM mappings are live.
	pmm_finish_init();
	return true;
}

static uint16_t pml1_index(uintptr_t v) { return (v >> PML_SHIFT_L1) & PML_IDX_MASK; }
static uint16_t pml2_index(uintptr_t v) { return (v >> PML_SHIFT_L2) & PML_IDX_MASK; }
static uint16_t pml3_index(uintptr_t v) { return (v >> PML_SHIFT_L3) & PML_IDX_MASK; }
static uint16_t pml4_index(uintptr_t v) { return (v >> PML_SHIFT_L4) & PML_IDX_MASK; }

static bool canonical_range(uintptr_t start, uint64_t size)
{
	if (size == 0 || start > UINTPTR_MAX - (size - 1))
		return false;

	uintptr_t end = start + size - 1;
	uint64_t start_top = (uint64_t)start >> 48;
	uint64_t end_top = (uint64_t)end >> 48;
	return (start_top == 0 && end_top == 0) ||
		   (start_top == 0xffff && end_top == 0xffff);
}

static uintptr_t alloc_pt_page_phys(void)
{
	uintptr_t p = (uintptr_t)palloc(1);
	if (p)
		memset((void *)PHYS_TO_VIRT(p), 0, PAGE_SIZE);
	return p;
}

static pagetable *table_from_entry(uint64_t entry)
{
	return (pagetable *)PHYS_TO_VIRT(entry & PAGE_FRAME_MASK);
}

static bool table_empty(pagetable *table)
{
	for (size_t i = 0; i < 512; i++)
		if (table->entries[i] & VMM_PRESENT)
			return false;
	return true;
}

static bool _map(uintptr_t pm_phys, uintptr_t virt, uintptr_t phys,
				 uint64_t flags)
{
	if (!pm_phys || (phys & ~(uintptr_t)PAGE_FRAME_MASK))
		return false;

	uint64_t i4 = pml4_index(virt);
	uint64_t i3 = pml3_index(virt);
	uint64_t i2 = pml2_index(virt);
	uint64_t i1 = pml1_index(virt);
	if (pm_phys != (uintptr_t)kernel_pm && i4 >= 256)
		return false;

	uint64_t table_flags = VMM_PRESENT | VMM_WRITABLE;
	if (flags & VMM_USER)
		table_flags |= VMM_USER;

	pagetable *pml4 = table_from_entry(pm_phys);
	uintptr_t new_pml3_phys = 0, new_pml2_phys = 0, new_pml1_phys = 0;
	pagetable *pml3;
	pagetable *pml2;
	pagetable *pml1;

	if (!(pml4->entries[i4] & VMM_PRESENT)) {
		new_pml3_phys = alloc_pt_page_phys();
		if (!new_pml3_phys)
			return false;
		pml4->entries[i4] = new_pml3_phys | table_flags;
	} else if (flags & VMM_USER) {
		pml4->entries[i4] |= VMM_USER;
	}
	pml3 = table_from_entry(pml4->entries[i4]);

	if (!(pml3->entries[i3] & VMM_PRESENT)) {
		new_pml2_phys = alloc_pt_page_phys();
		if (!new_pml2_phys)
			goto failed;
		pml3->entries[i3] = new_pml2_phys | table_flags;
	} else if (pml3->entries[i3] & (1ULL << 7)) {
		goto failed;
	} else if (flags & VMM_USER) {
		pml3->entries[i3] |= VMM_USER;
	}
	pml2 = table_from_entry(pml3->entries[i3]);

	if (!(pml2->entries[i2] & VMM_PRESENT)) {
		new_pml1_phys = alloc_pt_page_phys();
		if (!new_pml1_phys)
			goto failed;
		pml2->entries[i2] = new_pml1_phys | table_flags;
	} else if (pml2->entries[i2] & (1ULL << 7)) {
		goto failed;
	} else if (flags & VMM_USER) {
		pml2->entries[i2] |= VMM_USER;
	}
	pml1 = table_from_entry(pml2->entries[i2]);

	pml1->entries[i1] = (phys & PAGE_FRAME_MASK) |
						 (flags & ~PAGE_FRAME_MASK);
	if ((read_cr3() & PAGE_FRAME_MASK) == pm_phys)
		invlpg((void *)virt);
	return true;

failed:
	if (new_pml1_phys) {
		pml2->entries[i2] = 0;
		pfree((void *)new_pml1_phys, 1);
	}
	if (new_pml2_phys) {
		pml3->entries[i3] = 0;
		pfree((void *)new_pml2_phys, 1);
	}
	if (new_pml3_phys) {
		pml4->entries[i4] = 0;
		pfree((void *)new_pml3_phys, 1);
	}
	return false;
}

static bool _unmap(uintptr_t pm_phys, uintptr_t virt)
{
	if (!pm_phys)
		return false;

	uint64_t i4 = pml4_index(virt);
	uint64_t i3 = pml3_index(virt);
	uint64_t i2 = pml2_index(virt);
	uint64_t i1 = pml1_index(virt);
	if (pm_phys != (uintptr_t)kernel_pm && i4 >= 256)
		return false;

	pagetable *pml4 = table_from_entry(pm_phys);
	if (!(pml4->entries[i4] & VMM_PRESENT))
		return false;
	pagetable *pml3 = table_from_entry(pml4->entries[i4]);
	if (!(pml3->entries[i3] & VMM_PRESENT) ||
		(pml3->entries[i3] & (1ULL << 7)))
		return false;
	pagetable *pml2 = table_from_entry(pml3->entries[i3]);
	if (!(pml2->entries[i2] & VMM_PRESENT) ||
		(pml2->entries[i2] & (1ULL << 7)))
		return false;
	pagetable *pml1 = table_from_entry(pml2->entries[i2]);
	if (!(pml1->entries[i1] & VMM_PRESENT))
		return false;

	pml1->entries[i1] = 0;
	if ((read_cr3() & PAGE_FRAME_MASK) == pm_phys)
		invlpg((void *)virt);

	if (table_empty(pml1)) {
		uintptr_t pml1_phys = pml2->entries[i2] & PAGE_FRAME_MASK;
		pml2->entries[i2] = 0;
		pfree((void *)pml1_phys, 1);
		if (table_empty(pml2)) {
			uintptr_t pml2_phys = pml3->entries[i3] & PAGE_FRAME_MASK;
			pml3->entries[i3] = 0;
			pfree((void *)pml2_phys, 1);
			if (table_empty(pml3)) {
				uintptr_t pml3_phys = pml4->entries[i4] & PAGE_FRAME_MASK;
				pml4->entries[i4] = 0;
				pfree((void *)pml3_phys, 1);
			}
		}
	}
	return true;
}

bool map_pages(pagetable *pm, uintptr_t virt, uintptr_t phys, size_t size,
			   uint64_t flags)
{
	if (size == 0)
		return true;
	uintptr_t offset = virt & (PAGE_SIZE - 1);
	if (size > UINT64_MAX - offset)
		return false;
	uint64_t span = (uint64_t)size + offset;
	if (span > UINT64_MAX - (PAGE_SIZE - 1))
		return false;
	uint64_t bytes = ALIGN_UP(span, PAGE_SIZE);
	virt = ALIGN_DOWN(virt, PAGE_SIZE);
	phys = ALIGN_DOWN(phys, PAGE_SIZE);
	if (!canonical_range(virt, bytes) || phys > PAGE_FRAME_MASK ||
		bytes - PAGE_SIZE > PAGE_FRAME_MASK - phys)
		return false;
	uintptr_t pm_phys = pm ? (uintptr_t)pm : (uintptr_t)kernel_pm;
	if (!pm_phys)
		return false;

	spinlock_acquire(&paging_lock);
	bool success = true;
	for (uint64_t off = 0; off < bytes; off += PAGE_SIZE) {
		if (!_map(pm_phys, virt + off, phys + off, flags)) {
			success = false;
			break;
		}
	}
	spinlock_release(&paging_lock);
	return success;
}

bool map_page(pagetable *pm, uintptr_t virt, uintptr_t phys, uint64_t flags)
{
	return map_pages(pm, virt, phys, PAGE_SIZE, flags);
}

bool unmap_pages(pagetable *pm, uintptr_t virt, size_t size)
{
	if (size == 0)
		return true;
	uintptr_t offset = virt & (PAGE_SIZE - 1);
	if (size > UINT64_MAX - offset)
		return false;
	uint64_t span = (uint64_t)size + offset;
	if (span > UINT64_MAX - (PAGE_SIZE - 1))
		return false;
	uint64_t bytes = ALIGN_UP(span, PAGE_SIZE);
	virt = ALIGN_DOWN(virt, PAGE_SIZE);
	if (!canonical_range(virt, bytes))
		return false;
	uintptr_t pm_phys = pm ? (uintptr_t)pm : (uintptr_t)kernel_pm;
	if (!pm_phys)
		return false;

	spinlock_acquire(&paging_lock);
	bool success = true;
	for (uint64_t off = 0; off < bytes; off += PAGE_SIZE)
		if (!_unmap(pm_phys, virt + off))
			success = false;
	spinlock_release(&paging_lock);
	return success;
}

bool unmap_page(pagetable *pm, uintptr_t virt)
{
	return unmap_pages(pm, virt, PAGE_SIZE);
}

uintptr_t vget_phys(pagetable *pm, uintptr_t virt)
{
	uintptr_t pm_phys = pm ? (uintptr_t)pm : (uintptr_t)kernel_pm;
	if (!pm_phys || !canonical_range(virt, 1))
		return 0;

	spinlock_acquire(&paging_lock);
	pagetable *pml4 = table_from_entry(pm_phys);
	uint64_t e4 = pml4->entries[pml4_index(virt)];
	if (!(e4 & VMM_PRESENT))
		goto not_present;
	pagetable *pml3 = table_from_entry(e4);
	uint64_t e3 = pml3->entries[pml3_index(virt)];
	if (!(e3 & VMM_PRESENT) || (e3 & (1ULL << 7)))
		goto not_present;
	pagetable *pml2 = table_from_entry(e3);
	uint64_t e2 = pml2->entries[pml2_index(virt)];
	if (!(e2 & VMM_PRESENT) || (e2 & (1ULL << 7)))
		goto not_present;
	pagetable *pml1 = table_from_entry(e2);
	uint64_t e1 = pml1->entries[pml1_index(virt)];
	spinlock_release(&paging_lock);
	return (e1 & VMM_PRESENT) ? (e1 & PAGE_FRAME_MASK) |
								(virt & (PAGE_SIZE - 1)) : 0;

not_present:
	spinlock_release(&paging_lock);
	return 0;
}

uint64_t vget_flags(pagetable *pm, uintptr_t virt)
{
	uintptr_t pm_phys = pm ? (uintptr_t)pm : (uintptr_t)kernel_pm;
	if (!pm_phys || !canonical_range(virt, 1))
		return 0;

	spinlock_acquire(&paging_lock);
	pagetable *pml4 = table_from_entry(pm_phys);
	uint64_t e4 = pml4->entries[pml4_index(virt)];
	if (!(e4 & VMM_PRESENT))
		goto no_flags;
	pagetable *pml3 = table_from_entry(e4);
	uint64_t e3 = pml3->entries[pml3_index(virt)];
	if (!(e3 & VMM_PRESENT) || (e3 & (1ULL << 7)))
		goto no_flags;
	pagetable *pml2 = table_from_entry(e3);
	uint64_t e2 = pml2->entries[pml2_index(virt)];
	if (!(e2 & VMM_PRESENT) || (e2 & (1ULL << 7)))
		goto no_flags;
	pagetable *pml1 = table_from_entry(e2);
	uint64_t e1 = pml1->entries[pml1_index(virt)];
	spinlock_release(&paging_lock);
	return e1 & VMM_PRESENT ? e1 & ~PAGE_FRAME_MASK : 0;

no_flags:
	spinlock_release(&paging_lock);
	return 0;
}

pagetable *create_pagemap(void)
{
	if (!kernel_pm)
		return NULL;
	uintptr_t pm_phys = (uintptr_t)palloc(1);
	if (!pm_phys) {
		error("create_pagemap(): Failed to allocate memory for a new pm.\n");
		return NULL;
	}

	pagetable *new_pm = table_from_entry(pm_phys);
	memset(new_pm, 0, PAGE_SIZE);
	spinlock_acquire(&paging_lock);
	pagetable *kernel = table_from_entry((uintptr_t)kernel_pm);
	for (size_t i = 256; i < 512; i++)
		new_pm->entries[i] = kernel->entries[i];
	spinlock_release(&paging_lock);
	return (pagetable *)pm_phys;
}

void destroy_pagemap(pagetable *pm)
{
	if (!pm || pm == kernel_pm ||
		(read_cr3() & PAGE_FRAME_MASK) == (uintptr_t)pm) {
		if (pm)
			warn("Cannot destroy the kernel or currently active pagemap.\n");
		return;
	}

	spinlock_acquire(&paging_lock);
	pagetable *pml4 = table_from_entry((uintptr_t)pm);
	for (size_t i4 = 0; i4 < 256; i4++) {
		if (!(pml4->entries[i4] & VMM_PRESENT))
			continue;
		pagetable *pml3 = table_from_entry(pml4->entries[i4]);
		for (size_t i3 = 0; i3 < 512; i3++) {
			if (!(pml3->entries[i3] & VMM_PRESENT) ||
				(pml3->entries[i3] & (1ULL << 7)))
				continue;
			pagetable *pml2 = table_from_entry(pml3->entries[i3]);
			for (size_t i2 = 0; i2 < 512; i2++) {
				if (!(pml2->entries[i2] & VMM_PRESENT) ||
					(pml2->entries[i2] & (1ULL << 7)))
					continue;
				uintptr_t pml1_phys = pml2->entries[i2] & PAGE_FRAME_MASK;
				pfree((void *)pml1_phys, 1);
			}
			uintptr_t pml2_phys = pml3->entries[i3] & PAGE_FRAME_MASK;
			pfree((void *)pml2_phys, 1);
		}
		uintptr_t pml3_phys = pml4->entries[i4] & PAGE_FRAME_MASK;
		pfree((void *)pml3_phys, 1);
	}
	spinlock_release(&paging_lock);
	pfree(pm, 1);
}
