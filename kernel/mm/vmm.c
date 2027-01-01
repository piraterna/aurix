/*********************************************************************************/
/* Module Name:  vmm.c */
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

#include <aurix.h>
#include <lib/align.h>
#include <lib/string.h>
#include <mm/pmm.h>
#include <mm/vmm.h>

#define VMM_USER_TOP 0x0000800000000000ULL
#define VMM_KERNEL_BOTTOM 0xffff800000000000ULL

static bool range_valid(uint64_t start, uint64_t pages)
{
	if (start < VPM_MIN_ADDR || pages == 0 ||
		pages > UINT64_MAX / PAGE_SIZE)
		return false;

	uint64_t bytes = pages * PAGE_SIZE;
	if (start > UINT64_MAX - bytes)
		return false;

	uint64_t end = start + bytes - 1;
	bool start_user = start < VMM_USER_TOP;
	bool end_user = end < VMM_USER_TOP;
	bool start_kernel = start >= VMM_KERNEL_BOTTOM;
	bool end_kernel = end >= VMM_KERNEL_BOTTOM;
	return (start_user && end_user) || (start_kernel && end_kernel);
}

static bool physical_range_valid(uint64_t phys, size_t pages)
{
	if ((phys & (PAGE_SIZE - 1)) || pages == 0 ||
		phys > 0x000FFFFFFFFFF000ULL ||
		pages - 1 > (0x000FFFFFFFFFF000ULL - phys) / PAGE_SIZE)
		return false;
	return true;
}

static vregion_t *region_alloc(void)
{
	uintptr_t phys = (uintptr_t)palloc(1);
	if (!phys)
		return NULL;

	vregion_t *region = (vregion_t *)PHYS_TO_VIRT(phys);
	memset(region, 0, sizeof(*region));
	return region;
}

static void region_free(vregion_t *region)
{
	pfree((void *)VIRT_TO_PHYS(region), 1);
}

static void insert_region(vctx_t *ctx, vregion_t *region, vregion_t *prev,
						  vregion_t *next)
{
	region->prev = prev;
	region->next = next;
	if (prev)
		prev->next = region;
	else
		ctx->root = region;
	if (next)
		next->prev = region;
}

static void unlink_region(vctx_t *ctx, vregion_t *region)
{
	if (region->prev)
		region->prev->next = region->next;
	else
		ctx->root = region->next;
	if (region->next)
		region->next->prev = region->prev;
}

static vregion_t *find_region(vctx_t *ctx, uint64_t addr)
{
	for (vregion_t *region = ctx->root; region; region = region->next) {
		if (addr < region->start)
			return NULL;
		if (addr - region->start < region->pages * PAGE_SIZE)
			return region;
	}
	return NULL;
}

static bool range_free(vctx_t *ctx, uint64_t start, uint64_t pages,
					   vregion_t **prev_out, vregion_t **next_out)
{
	if (!range_valid(start, pages))
		return false;

	uint64_t end = start + pages * PAGE_SIZE;
	vregion_t *prev = NULL;
	vregion_t *next = ctx->root;

	while (next && next->start < start) {
		prev = next;
		next = next->next;
	}

	if ((prev && prev->start + prev->pages * PAGE_SIZE > start) ||
		(next && end > next->start))
		return false;

	if (prev_out)
		*prev_out = prev;
	if (next_out)
		*next_out = next;
	return true;
}

static uint64_t find_gap(vctx_t *ctx, size_t pages)
{
	uint64_t start = ctx->start;
	if (start < VPM_MIN_ADDR)
		start = VPM_MIN_ADDR;
	if (start & (PAGE_SIZE - 1)) {
		if (start > UINT64_MAX - (PAGE_SIZE - 1))
			return 0;
		start = ALIGN_UP(start, PAGE_SIZE);
	}

	uint64_t bytes = (uint64_t)pages * PAGE_SIZE;
	for (vregion_t *region = ctx->root; region; region = region->next) {
		uint64_t region_end = region->start + region->pages * PAGE_SIZE;
		if (region_end <= start)
			continue;
		if (range_valid(start, pages) && start <= region->start &&
			bytes <= region->start - start)
			return start;
		if (region_end > start)
			start = region_end;
		if (start > UINT64_MAX - (PAGE_SIZE - 1))
			return 0;
		start = ALIGN_UP(start, PAGE_SIZE);
	}
	return range_valid(start, pages) ? start : 0;
}

static vregion_t *reserve_locked(vctx_t *ctx, uint64_t start, size_t pages,
								 uint64_t flags)
{
	vregion_t *prev;
	vregion_t *next;
	if (!range_free(ctx, start, pages, &prev, &next))
		return NULL;

	vregion_t *region = region_alloc();
	if (!region)
		return NULL;

	region->start = start;
	region->pages = pages;
	region->flags = flags;
	insert_region(ctx, region, prev, next);
	return region;
}

static bool map_region(vctx_t *ctx, vregion_t *region, uint64_t phys)
{
	if (region->flags & VALLOC_NO_PRESENT)
		return true;

	for (uint64_t i = 0; i < region->pages; i++)
		if (vget_flags(ctx->pagemap, region->start + i * PAGE_SIZE) &
			VMM_PRESENT)
			return false;

	if (map_pages(ctx->pagemap, region->start, phys,
				  region->pages * PAGE_SIZE,
				  VFLAGS_TO_PFLAGS(region->flags)))
		return true;

	unmap_pages(ctx->pagemap, region->start,
				region->pages * PAGE_SIZE);
	return false;
}

vctx_t *vinit(pagetable *pm, uint64_t start)
{
	if (!pm)
		pm = kernel_pm;
	if (!pm || start > UINT64_MAX - (PAGE_SIZE - 1))
		return NULL;

	start = ALIGN_UP(start, PAGE_SIZE);
	if (start < VPM_MIN_ADDR || !range_valid(start, 1))
		return NULL;

	uintptr_t phys = (uintptr_t)palloc(1);
	if (!phys)
		return NULL;

	vctx_t *ctx = (vctx_t *)PHYS_TO_VIRT(phys);
	memset(ctx, 0, sizeof(*ctx));
	ctx->pagemap = pm;
	ctx->start = start;
	spinlock_init(&ctx->lock);
	return ctx;
}

void vdestroy(vctx_t *ctx)
{
	if (!ctx)
		return;

	spinlock_acquire(&ctx->lock);
	vregion_t *region = ctx->root;
	while (region) {
		vregion_t *next = region->next;
		if (!(region->flags & VALLOC_NO_PRESENT))
			unmap_pages(ctx->pagemap, region->start,
						region->pages * PAGE_SIZE);
		if (region->owns_phys)
			pfree((void *)(uintptr_t)region->phys, region->pages);
		region_free(region);
		region = next;
	}
	spinlock_release(&ctx->lock);
	pfree((void *)VIRT_TO_PHYS(ctx), 1);
}

void *valloc(vctx_t *ctx, size_t pages, uint64_t flags)
{
	if (!ctx || pages == 0 || pages > UINT64_MAX / PAGE_SIZE)
		return NULL;

	spinlock_acquire(&ctx->lock);
	uint64_t start = find_gap(ctx, pages);
	vregion_t *region = start ? reserve_locked(ctx, start, pages, flags) : NULL;
	if (!region) {
		spinlock_release(&ctx->lock);
		return NULL;
	}

	if (flags & VALLOC_NO_PRESENT) {
		spinlock_release(&ctx->lock);
		return (void *)(uintptr_t)start;
	}

	uintptr_t phys = (uintptr_t)palloc(pages);
	if (!phys || !map_region(ctx, region, phys)) {
		if (phys)
			pfree((void *)phys, pages);
		unlink_region(ctx, region);
		region_free(region);
		spinlock_release(&ctx->lock);
		return NULL;
	}
	region->phys = phys;
	region->owns_phys = true;
	spinlock_release(&ctx->lock);
	return (void *)(uintptr_t)start;
}

void *vreserve(vctx_t *ctx, uint64_t vaddr, size_t pages, uint64_t flags)
{
	if (!ctx || pages == 0 || (vaddr & (PAGE_SIZE - 1)))
		return NULL;

	spinlock_acquire(&ctx->lock);
	vregion_t *region = reserve_locked(ctx, vaddr, pages,
									   flags | VALLOC_NO_PRESENT);
	spinlock_release(&ctx->lock);
	return region ? (void *)(uintptr_t)vaddr : NULL;
}

void *vallocatv(vctx_t *ctx, uint64_t vaddr, size_t pages, uint64_t flags)
{
	if (!ctx || pages == 0 || (vaddr & (PAGE_SIZE - 1)) ||
		pages > UINT64_MAX / PAGE_SIZE)
		return NULL;

	spinlock_acquire(&ctx->lock);
	vregion_t *region = reserve_locked(ctx, vaddr, pages, flags);
	if (!region) {
		spinlock_release(&ctx->lock);
		return NULL;
	}

	if (flags & VALLOC_NO_PRESENT) {
		spinlock_release(&ctx->lock);
		return (void *)(uintptr_t)vaddr;
	}

	uintptr_t phys = (uintptr_t)palloc(pages);
	if (!phys || !map_region(ctx, region, phys)) {
		if (phys)
			pfree((void *)phys, pages);
		unlink_region(ctx, region);
		region_free(region);
		spinlock_release(&ctx->lock);
		return NULL;
	}
	region->phys = phys;
	region->owns_phys = true;
	spinlock_release(&ctx->lock);
	return (void *)(uintptr_t)vaddr;
}

void *vallocatp(vctx_t *ctx, size_t pages, uint64_t flags, uint64_t phys)
{
	if (!ctx || !physical_range_valid(phys, pages))
		return NULL;

	spinlock_acquire(&ctx->lock);
	uint64_t start = find_gap(ctx, pages);
	vregion_t *region = start ? reserve_locked(ctx, start, pages, flags) : NULL;
	if (!region || !map_region(ctx, region, phys)) {
		if (region) {
			unlink_region(ctx, region);
			region_free(region);
		}
		spinlock_release(&ctx->lock);
		return NULL;
	}
	region->phys = phys;
	spinlock_release(&ctx->lock);
	return (void *)(uintptr_t)start;
}

void *vmap_mmio(vctx_t *ctx, uint64_t phys, size_t size)
{
	if (!ctx || size == 0)
		return NULL;

	uint64_t page_offset = phys & (PAGE_SIZE - 1);
	if (size > UINT64_MAX - page_offset)
		return NULL;
	uint64_t span = size + page_offset;
	if (span > UINT64_MAX - (PAGE_SIZE - 1))
		return NULL;
	uint64_t bytes = ALIGN_UP(span, PAGE_SIZE);
	uint64_t aligned_phys = ALIGN_DOWN(phys, PAGE_SIZE);
	uint64_t page_count_u64 = bytes / PAGE_SIZE;
	if (page_count_u64 > SIZE_MAX ||
		!physical_range_valid(aligned_phys, (size_t)page_count_u64))
		return NULL;
	size_t page_count = (size_t)page_count_u64;

	spinlock_acquire(&ctx->lock);
	uint64_t start = find_gap(ctx, page_count);
	vregion_t *region =
		start ? reserve_locked(ctx, start, page_count, VALLOC_RW | VALLOC_MMIO)
			  : NULL;
	if (!region) {
		spinlock_release(&ctx->lock);
		return NULL;
	}

	bool pages_free = true;
	for (size_t i = 0; i < page_count; i++) {
		if (vget_flags(ctx->pagemap, start + i * PAGE_SIZE) & VMM_PRESENT) {
			pages_free = false;
			break;
		}
	}
	uint64_t map_flags =
		VMM_PRESENT | VMM_WRITABLE | VMM_NX | VMM_WRITETHROUGH |
		VMM_CACHE_DISABLE;
	if (!pages_free ||
		!map_pages(ctx->pagemap, start, aligned_phys, (size_t)bytes,
				   map_flags)) {
		if (pages_free)
			unmap_pages(ctx->pagemap, start, (size_t)bytes);
		unlink_region(ctx, region);
		region_free(region);
		spinlock_release(&ctx->lock);
		return NULL;
	}

	region->phys = aligned_phys;
	region->map_offset = page_offset;
	region->owns_phys = false;
	spinlock_release(&ctx->lock);
	return (void *)(uintptr_t)(start + page_offset);
}

bool vunmap_mmio(vctx_t *ctx, void *mapping)
{
	if (!ctx || !mapping)
		return false;

	uint64_t address = (uintptr_t)mapping;
	spinlock_acquire(&ctx->lock);
	vregion_t *region = find_region(ctx, address);
	if (!region || !(region->flags & VALLOC_MMIO) ||
		address != region->start + region->map_offset) {
		spinlock_release(&ctx->lock);
		return false;
	}

	if (!unmap_pages(ctx->pagemap, region->start,
					 region->pages * PAGE_SIZE)) {
		spinlock_release(&ctx->lock);
		return false;
	}
	unlink_region(ctx, region);
	region_free(region);
	spinlock_release(&ctx->lock);
	return true;
}

void *vadd(vctx_t *ctx, uint64_t vaddr, uint64_t paddr, size_t pages,
		   uint64_t flags)
{
	if (!ctx || pages == 0 || (vaddr & (PAGE_SIZE - 1)) ||
		!physical_range_valid(paddr, pages))
		return NULL;

	spinlock_acquire(&ctx->lock);
	vregion_t *region = reserve_locked(ctx, vaddr, pages, flags);
	if (!region || !map_region(ctx, region, paddr)) {
		if (region) {
			unlink_region(ctx, region);
			region_free(region);
		}
		spinlock_release(&ctx->lock);
		return NULL;
	}
	region->phys = paddr;
	spinlock_release(&ctx->lock);
	return (void *)(uintptr_t)vaddr;
}

static void free_range_locked(vctx_t *ctx, uint64_t vaddr, size_t pages)
{
	vregion_t *region = find_region(ctx, vaddr);
	if (!region || pages > region->pages ||
		vaddr < region->start ||
		((region->flags & VALLOC_MMIO) &&
		 (vaddr != region->start || pages != region->pages)) ||
		pages > (region->start + region->pages * PAGE_SIZE - vaddr) /
					PAGE_SIZE) {
		return;
	}

	uint64_t offset_pages = (vaddr - region->start) / PAGE_SIZE;
	uint64_t old_pages = region->pages;
	uint64_t removed_end = offset_pages + pages;
	vregion_t *tail = NULL;
	if (offset_pages != 0 && removed_end != old_pages) {
		tail = region_alloc();
		if (!tail)
			return;
		tail->start = vaddr + pages * PAGE_SIZE;
		tail->pages = old_pages - removed_end;
		tail->flags = region->flags;
		tail->phys = region->phys + removed_end * PAGE_SIZE;
		tail->map_offset = region->map_offset;
		tail->owns_phys = region->owns_phys;
	}

	if (!(region->flags & VALLOC_NO_PRESENT))
		unmap_pages(ctx->pagemap, vaddr, pages * PAGE_SIZE);
	if (region->owns_phys)
		pfree((void *)(uintptr_t)(region->phys + offset_pages * PAGE_SIZE),
			  pages);

	if (offset_pages == 0 && removed_end == old_pages) {
		unlink_region(ctx, region);
		region_free(region);
	} else if (offset_pages == 0) {
		region->start += pages * PAGE_SIZE;
		region->pages -= pages;
		if (region->owns_phys)
			region->phys += pages * PAGE_SIZE;
	} else if (removed_end == old_pages) {
		region->pages = offset_pages;
	} else {
		insert_region(ctx, tail, region, region->next);
		region->pages = offset_pages;
	}
}

void vfree_range(vctx_t *ctx, uint64_t vaddr, size_t pages)
{
	if (!ctx || pages == 0 || (vaddr & (PAGE_SIZE - 1)) ||
		pages > UINT64_MAX / PAGE_SIZE)
		return;

	spinlock_acquire(&ctx->lock);
	free_range_locked(ctx, vaddr, pages);
	spinlock_release(&ctx->lock);
}

void vfree(vctx_t *ctx, void *ptr)
{
	if (!ctx || !ptr)
		return;

	uint64_t addr = (uintptr_t)ptr;
	spinlock_acquire(&ctx->lock);
	vregion_t *region = find_region(ctx, addr);
	if (region && region->start == addr)
		free_range_locked(ctx, addr, region->pages);
	spinlock_release(&ctx->lock);
}

vregion_t *vget(vctx_t *ctx, uint64_t vaddr)
{
	if (!ctx)
		return NULL;
	spinlock_acquire(&ctx->lock);
	vregion_t *region = find_region(ctx, vaddr);
	spinlock_release(&ctx->lock);
	return region;
}
