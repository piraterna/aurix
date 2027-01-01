/*********************************************************************************/
/* Module Name:  mmio.c */
/* Project:      AurixOS */
/*                                                                               */
/* Copyright (c) 2024-2026 Jozef Nagy */
/*                                                                               */
/* This source is subject to the MIT License. */
/* See License.txt in the root of this repository. */
/* All other rights reserved. */
/*********************************************************************************/

#include <aurix.h>
#include <boot/axprot.h>
#include <lib/align.h>
#include <mm/vmm.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static bool mmio_range_is_reserved(uint64_t start, uint64_t end)
{
	if (!boot_params || !boot_params->mmap || start >= end)
		return false;

	for (uint32_t i = 0; i < boot_params->mmap_entries; i++) {
		const struct aurix_memmap *entry = &boot_params->mmap[i];
		uint64_t entry_end = entry->base + entry->size;
		if (entry_end < entry->base)
			continue;
		if (start >= entry->base && end <= entry_end &&
			(entry->type == AURIX_MMAP_RESERVED ||
			 entry->type == AURIX_MMAP_ACPI_MAPPED_IO))
			return true;
	}
	return false;
}

int ax_mmio_map(uint64_t physical_address, size_t size, void **mapping_out)
{
	if (!mapping_out)
		return -1;
	*mapping_out = NULL;
	if (!kvctx || physical_address == 0 || size == 0 ||
		size > UINT64_MAX - physical_address)
		return -1;

	uint64_t start = ALIGN_DOWN(physical_address, PAGE_SIZE);
	uint64_t requested_end = physical_address + size;
	if (requested_end > UINT64_MAX - (PAGE_SIZE - 1))
		return -1;
	uint64_t end = ALIGN_UP(requested_end, PAGE_SIZE);
	if (!mmio_range_is_reserved(start, end))
		return -1;

	void *mapping = vmap_mmio(kvctx, physical_address, size);
	if (!mapping)
		return -1;
	*mapping_out = mapping;
	return 0;
}

int ax_mmio_unmap(void *mapping)
{
	return vunmap_mmio(kvctx, mapping) ? 0 : -1;
}
