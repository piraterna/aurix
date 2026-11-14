/*********************************************************************************/
/* Module Name:  pmm.c */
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

#include <boot/axprot.h>

#include <mm/pmm.h>
#include <mm/vmm.h>

#include <lib/align.h>
#include <lib/string.h>

#include <aurix.h>

#define MAX_ORDER 52
/* Bootstrap allocations stay below 1 GiB until the kernel HHDM is active. */
#define PMM_EARLY_LIMIT (1ULL << 30)
#define PMM_LOW_ZONE_LIMIT (2ULL << 30)
#define PMM_ZONE_COUNT 3
#define PAGE_PENDING 0xfcU
#define PAGE_ALLOCATED 0xfdU
#define PAGE_RESERVED 0xfeU
#define PAGE_UNAVAILABLE 0xffU
#define PAGE_FREE_ORDER(order) ((uint8_t)((order) + 1))

struct free_block {
	struct free_block *prev;
	struct free_block *next;
};

uint64_t used_pages;
uint64_t usable_pages;
static uint64_t free_pages;
static spinlock_t pmm_lock;
static struct free_block *free_lists[PMM_ZONE_COUNT][MAX_ORDER + 1];
static uint8_t *page_states;
static uint64_t managed_pages;
static uint64_t metadata_base;
static uint64_t metadata_size;
static uint8_t late_memory_added;

static char *type_to_str(int type)
{
	switch (type) {
	case AURIX_MMAP_RESERVED:
		return "reserved";
	case AURIX_MMAP_ACPI_RECLAIMABLE:
		return "acpi reclaimable";
	case AURIX_MMAP_ACPI_MAPPED_IO:
		return "acpi mapped io";
	case AURIX_MMAP_ACPI_MAPPED_IO_PORTSPACE:
		return "acpi mapped io portspace";
	case AURIX_MMAP_ACPI_NVS:
		return "acpi nvs";
	case AURIX_MMAP_KERNEL:
		return "kernel";
	case AURIX_MMAP_BOOTLOADER_RECLAIMABLE:
		return "bootloader reclaimable";
	case AURIX_MMAP_FRAMEBUFFER:
		return "framebuffer";
	case AURIX_MMAP_USABLE:
		return "usable";
	default:
		return "unknown";
	}
}

static inline uint64_t block_pages(uint32_t order)
{
	return 1ULL << order;
}

static inline struct free_block *block_node(uint64_t pfn)
{
	return (struct free_block *)PHYS_TO_VIRT(pfn * PAGE_SIZE);
}

static inline uint32_t block_zone(uint64_t pfn)
{
	if (pfn < PMM_EARLY_LIMIT / PAGE_SIZE)
		return 0;
	return pfn < PMM_LOW_ZONE_LIMIT / PAGE_SIZE ? 1 : 2;
}

static void add_free_block(uint64_t pfn, uint32_t order)
{
	struct free_block *block = block_node(pfn);
	struct free_block **list = &free_lists[block_zone(pfn)][order];
	struct free_block *head = *list;

	block->prev = NULL;
	block->next = head;
	if (head)
		head->prev = block;
	*list = block;
	page_states[pfn] = PAGE_FREE_ORDER(order);
}

static void remove_free_block(uint64_t pfn, uint32_t order)
{
	struct free_block *block = block_node(pfn);
	struct free_block **list = &free_lists[block_zone(pfn)][order];

	if (block->prev)
		block->prev->next = block->next;
	else
		*list = block->next;
	if (block->next)
		block->next->prev = block->prev;
	page_states[pfn] = 0;
}

static void add_free_range(uint64_t pfn, uint64_t pages)
{
	while (pages) {
		uint32_t order = 0;
		while (order < MAX_ORDER &&
			   (block_pages(order + 1) <= pages) &&
			   ((pfn & (block_pages(order + 1) - 1)) == 0))
			order++;

		uint64_t block_start = pfn;
		uint64_t chunk_pages = block_pages(order);
		uint64_t buddy = block_start ^ chunk_pages;
		while (order < MAX_ORDER && buddy < managed_pages &&
			   page_states[buddy] == PAGE_FREE_ORDER(order)) {
			remove_free_block(buddy, order);
			if (buddy < block_start)
				block_start = buddy;
			order++;
			buddy = block_start ^ block_pages(order);
		}

		add_free_block(block_start, order);
		pfn += chunk_pages;
		pages -= chunk_pages;
	}
}

static void release_allocated_range(uint64_t pfn, uint64_t pages)
{
	uint64_t run_start = 0;
	uint64_t run_pages = 0;
	uint64_t released = 0;

	for (uint64_t i = 0; i < pages; i++) {
		if (page_states[pfn + i] == PAGE_ALLOCATED) {
			page_states[pfn + i] = 0;
			if (run_pages == 0)
				run_start = pfn + i;
			run_pages++;
			released++;
		} else if (run_pages) {
			add_free_range(run_start, run_pages);
			run_pages = 0;
		}
	}

	if (run_pages)
		add_free_range(run_start, run_pages);

	free_pages += released;
	if (used_pages >= released)
		used_pages -= released;
}

static void reserve_region(uint64_t base, uint64_t size)
{
	if (size == 0 || base > UINT64_MAX - size)
		return;

	uint64_t end = base + size;
	uint64_t first = base / PAGE_SIZE;
	uint64_t last = end / PAGE_SIZE + (end % PAGE_SIZE != 0);
	if (last > managed_pages)
		last = managed_pages;

	for (uint64_t pfn = first; pfn < last; pfn++) {
		if (page_states[pfn] == PAGE_UNAVAILABLE)
			page_states[pfn] = PAGE_RESERVED;
	}
}

static uint8_t has_reserved_overlap(uint64_t start, uint64_t end)
{
	for (uint64_t i = 0; i < boot_params->mmap_entries; i++) {
		struct aurix_memmap *e = &boot_params->mmap[i];
		if (e->type == AURIX_MMAP_USABLE || e->size == 0)
			continue;
		if (e->base > UINT64_MAX - e->size)
			return 1;

		uint64_t reserved_start = ALIGN_DOWN(e->base, PAGE_SIZE);
		uint64_t reserved_end =
			ALIGN_UP((uint64_t)e->base + e->size, PAGE_SIZE);
		if (start < reserved_end && reserved_start < end)
			return 1;
	}
	return 0;
}

static void mark_usable_region(uint64_t start, uint64_t end)
{
	start = ALIGN_UP(start, PAGE_SIZE);
	end = ALIGN_DOWN(end, PAGE_SIZE);
	if (end <= start)
		return;

	uint64_t first = start / PAGE_SIZE;
	uint64_t last = end / PAGE_SIZE;
	if (last > managed_pages)
		last = managed_pages;

	for (uint64_t pfn = first; pfn < last; pfn++) {
		if (page_states[pfn] == PAGE_UNAVAILABLE) {
			page_states[pfn] = PAGE_PENDING;
			usable_pages++;
		}
	}
}

static void add_pending_region(uint64_t start, uint64_t end)
{
	start = ALIGN_UP(start, PAGE_SIZE);
	end = ALIGN_DOWN(end, PAGE_SIZE);
	if (end <= start)
		return;

	uint64_t pfn = start / PAGE_SIZE;
	uint64_t last = end / PAGE_SIZE;
	if (last > managed_pages)
		last = managed_pages;

	while (pfn < last) {
		if (page_states[pfn] != PAGE_PENDING) {
			pfn++;
			continue;
		}

		uint64_t run_start = pfn;
		do {
			page_states[pfn++] = 0;
		} while (pfn < last && page_states[pfn] == PAGE_PENDING);

		uint64_t run_pages = pfn - run_start;
		add_free_range(run_start, run_pages);
		free_pages += run_pages;
	}
}

void pmm_init(void)
{
	spinlock_init(&pmm_lock);
	memset(free_lists, 0, sizeof(free_lists));
	page_states = NULL;
	managed_pages = 0;
	metadata_base = 0;
	metadata_size = 0;
	late_memory_added = 0;
	free_pages = 0;
	usable_pages = 0;

	uint64_t high = 0;
	debug("Dumping memory map:\n");
	for (uint64_t i = 0; i < boot_params->mmap_entries; i++) {
		struct aurix_memmap *e = &boot_params->mmap[i];
		uint64_t end = (uint64_t)e->base + e->size;

		if (e->type == AURIX_MMAP_USABLE) {
			if (end < e->base) {
				error("pmm: invalid usable region\n");
				kpanicf(NULL, "pmm: invalid memory map");
			}
			if (end > high)
				high = end;
		}

		debug("Entry %u: 0x%llx, size=%llu bytes, type=%s\n", i, e->base,
			  e->size, type_to_str(e->type));
	}

	managed_pages = high / PAGE_SIZE + (high % PAGE_SIZE != 0);
	if (managed_pages == 0) {
		error("pmm: invalid physical memory range\n");
		kpanicf(NULL, "pmm: invalid memory map");
	}

	if (managed_pages > UINT64_MAX - (PAGE_SIZE - 1)) {
		error("pmm: allocator metadata size overflow\n");
		kpanicf(NULL, "pmm: metadata size overflow");
	}
	metadata_size = ALIGN_UP(managed_pages, PAGE_SIZE);

	uint8_t metadata_found = 0;
	for (uint64_t i = 0; i < boot_params->mmap_entries; i++) {
		struct aurix_memmap *e = &boot_params->mmap[i];
		if (e->type != AURIX_MMAP_USABLE)
			continue;

		uint64_t start = ALIGN_UP(e->base, PAGE_SIZE);
		uint64_t end = ALIGN_DOWN((uint64_t)e->base + e->size, PAGE_SIZE);
		if (end >= start && end - start >= metadata_size &&
			!has_reserved_overlap(start, start + metadata_size)) {
			metadata_base = start;
			metadata_found = 1;
			break;
		}
	}

	if (!metadata_found) {
		error("pmm: failed to allocate buddy metadata\n");
		kpanicf(NULL, "pmm: failed to allocate buddy metadata");
	}

	page_states = (uint8_t *)PHYS_TO_VIRT(metadata_base);
	memset(page_states, PAGE_UNAVAILABLE, metadata_size);

	for (uint64_t i = 0; i < boot_params->mmap_entries; i++) {
		struct aurix_memmap *e = &boot_params->mmap[i];
		if (e->type != AURIX_MMAP_USABLE)
			reserve_region(e->base, e->size);
	}

	reserve_region(0, 0x100000);
	uint64_t metadata_first = metadata_base / PAGE_SIZE;
	uint64_t metadata_last = (metadata_base + metadata_size) / PAGE_SIZE;
	for (uint64_t pfn = metadata_first; pfn < metadata_last; pfn++)
		page_states[pfn] = PAGE_RESERVED;
	if (managed_pages > 0)
		page_states[0] = PAGE_RESERVED;

	for (uint64_t i = 0; i < boot_params->mmap_entries; i++) {
		struct aurix_memmap *e = &boot_params->mmap[i];
		if (e->type != AURIX_MMAP_USABLE)
			continue;

		uint64_t start = ALIGN_UP(e->base, PAGE_SIZE);
		uint64_t end = ALIGN_DOWN((uint64_t)e->base + e->size, PAGE_SIZE);
		mark_usable_region(start, end);

		uint64_t early_end = end < PMM_EARLY_LIMIT ? end : PMM_EARLY_LIMIT;
		if (start < early_end)
			add_pending_region(start, early_end);
	}

	used_pages = managed_pages - free_pages;
}

void pmm_finish_init(void)
{
	if (!page_states || late_memory_added)
		return;

	for (uint64_t i = 0; i < boot_params->mmap_entries; i++) {
		struct aurix_memmap *e = &boot_params->mmap[i];
		if (e->type != AURIX_MMAP_USABLE)
			continue;

		uint64_t start = ALIGN_UP(e->base, PAGE_SIZE);
		uint64_t end = ALIGN_DOWN((uint64_t)e->base + e->size, PAGE_SIZE);
		if (end <= PMM_EARLY_LIMIT)
			continue;
		if (start < PMM_EARLY_LIMIT)
			start = PMM_EARLY_LIMIT;
		if (end <= start)
			continue;

		uint64_t before = free_pages;
		add_pending_region(start, end);
		uint64_t added = free_pages - before;
		if (used_pages >= added)
			used_pages -= added;
	}

	late_memory_added = 1;
}

void pmm_reclaim_bootparms(void)
{
	if (boot_params->mmap_entries == 0 || boot_params->mmap_entries > 1000) {
		error("Invalid mmap_entries: %llu\n", boot_params->mmap_entries);
		return;
	}

	for (uint64_t i = 0; i < boot_params->mmap_entries; i++) {
		struct aurix_memmap *e = &boot_params->mmap[i];

		if (e->type == AURIX_MMAP_BOOTLOADER_RECLAIMABLE ||
			e->type == AURIX_MMAP_ACPI_RECLAIMABLE) {
			uint64_t start = ALIGN_UP(e->base, PAGE_SIZE);
			uint64_t end = ALIGN_DOWN((uint64_t)e->base + e->size, PAGE_SIZE);
			if (end <= start)
				continue;

			uint64_t pages = (end - start) / PAGE_SIZE;
			uint64_t first = start / PAGE_SIZE;
			if (first >= managed_pages)
				continue;
			if (pages > managed_pages - first)
				pages = managed_pages - first;
			if (pages == 0)
				continue;

			uint64_t recovered = 0;
			spinlock_acquire(&pmm_lock);
			for (uint64_t pfn = first; pfn < first + pages; pfn++) {
				if (page_states[pfn] == PAGE_RESERVED) {
					page_states[pfn] = PAGE_ALLOCATED;
					recovered++;
				}
			}
			usable_pages += recovered;
			spinlock_release(&pmm_lock);

			e->type = AURIX_MMAP_USABLE;
			pfree((void *)start, pages);
		}
	}
}

void *palloc(size_t pages)
{
	if (!page_states || managed_pages == 0) {
		error("pmm: allocator not initialized\n");
		kpanicf(NULL, "pmm: not initialized");
	}

	if (pages == 0) {
		warn("palloc: zero pages requested\n");
		return NULL;
	}

	if (pages > UINTPTR_MAX / PAGE_SIZE) {
		warn("palloc: request too large (pages=%zu)\n", pages);
		return NULL;
	}

	spinlock_acquire(&pmm_lock);
	if (pages > free_pages) {
		spinlock_release(&pmm_lock);
		warn("palloc: request too large (pages=%zu free=%llu)\n", pages,
			 free_pages);
		return NULL;
	}

	uint32_t order = 0;
	while (order < MAX_ORDER && block_pages(order) < pages)
		order++;
	if (block_pages(order) < pages) {
		spinlock_release(&pmm_lock);
		warn("palloc: request exceeds maximum buddy block\n");
		return NULL;
	}

	uint32_t zone = 0;
	uint32_t found_order = order;
	for (; zone < PMM_ZONE_COUNT; zone++) {
		found_order = order;
		while (found_order <= MAX_ORDER &&
			   !free_lists[zone][found_order])
			found_order++;
		if (found_order <= MAX_ORDER)
			break;
	}
	if (zone == PMM_ZONE_COUNT) {
		spinlock_release(&pmm_lock);
		warn("palloc: no contiguous block available for %zu pages\n", pages);
		return NULL;
	}

	struct free_block *block = free_lists[zone][found_order];
	uint64_t pfn = (VIRT_TO_PHYS(block) / PAGE_SIZE);
	remove_free_block(pfn, found_order);

	while (found_order > order) {
		found_order--;
		uint64_t upper = pfn + block_pages(found_order);
		add_free_block(upper, found_order);
	}

	uint64_t allocated_block_pages = block_pages(order);
	for (size_t i = 0; i < pages; i++)
		page_states[pfn + i] = PAGE_ALLOCATED;
	if (allocated_block_pages > pages)
		add_free_range(pfn + pages, allocated_block_pages - pages);

	free_pages -= pages;
	used_pages += pages;
	spinlock_release(&pmm_lock);

	void *phys = (void *)(pfn * PAGE_SIZE);
	memset((void *)PHYS_TO_VIRT(phys), 0, pages * PAGE_SIZE);
	return phys;
}

void pfree(void *ptr, size_t pages)
{
	if (!page_states || managed_pages == 0) {
		error("pmm: allocator not initialized\n");
		kpanicf(NULL, "pmm: not initialized");
	}

	if (!ptr) {
		warn("pfree: NULL ptr\n");
		return;
	}

	if (!IS_PAGE_ALIGNED(ptr)) {
		warn("pfree: unaligned ptr=%p\n", ptr);
		return;
	}

	if (pages == 0) {
		warn("pfree: zero pages for ptr=%p\n", ptr);
		return;
	}

	uint64_t start = (uintptr_t)ptr / PAGE_SIZE;
	if (start >= managed_pages || pages > managed_pages - start) {
		error("pfree: out of range (start=%llu pages=%zu entries=%llu)\n",
			  start, pages, managed_pages);
		kpanicf(NULL, "pmm: pfree range out of bounds");
	}

	spinlock_acquire(&pmm_lock);
	release_allocated_range(start, pages);
	spinlock_release(&pmm_lock);
}

uint64_t pmm_free_pages(void)
{
	return free_pages;
}

uint64_t pmm_used_pages(void)
{
	return used_pages;
}

uint64_t pmm_usable_pages(void)
{
	return usable_pages;
}
