/*********************************************************************************/
/* Module Name:  heap.c */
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

#include <mm/heap.h>
#include <mm/pmm.h>

#include <aurix.h>
#include <lib/align.h>
#include <lib/string.h>

static struct slab *cache_slabs[SLAB_CACHE_COUNT];
static vctx_t *active_ctx;
static spinlock_t heap_lock;
static uint8_t heap_initialized;

static inline uintptr_t slab_page_base(const void *ptr)
{
	return (uintptr_t)ptr & ~((uintptr_t)PAGE_SIZE - 1);
}

static size_t object_slot_size(size_t object_size)
{
	return object_size + SLAB_PREFIX_SIZE;
}

static void slab_list_insert(struct slab **head, struct slab *slab)
{
	slab->prev = NULL;
	slab->next = *head;
	if (*head)
		(*head)->prev = slab;
	*head = slab;
}

static void slab_list_remove(struct slab **head, struct slab *slab)
{
	if (slab->prev)
		slab->prev->next = slab->next;
	else
		*head = slab->next;
	if (slab->next)
		slab->next->prev = slab->prev;
	slab->prev = NULL;
	slab->next = NULL;
}

static struct slab *slab_create(vctx_t *ctx, uint16_t cache_index)
{
	struct slab *slab = (struct slab *)valloc(ctx, 1, VALLOC_RW);
	if (!slab)
		return NULL;

	memset(slab, 0, PAGE_SIZE);
	slab->magic = SLAB_MAGIC;
	slab->kind = SLAB_KIND_OBJECT;
	slab->cache_index = cache_index;
	slab->pages = 1;
	slab->ctx = ctx;
	slab->slot_size = (uint32_t)object_slot_size(cache_sizes[cache_index]);
	slab->objects_offset =
		(uint32_t)ALIGN_UP(sizeof(*slab), SLAB_PREFIX_SIZE);
	slab->object_count =
		(uint16_t)((PAGE_SIZE - slab->objects_offset) / slab->slot_size);
	if (slab->object_count == 0 ||
		slab->object_count > SLAB_BITMAP_WORDS * 64) {
		vfree(ctx, slab);
		return NULL;
	}

	for (uint16_t i = slab->object_count; i > 0; i--) {
		uintptr_t slot = (uintptr_t)slab + slab->objects_offset +
						 (size_t)(i - 1) * slab->slot_size;
		void *object = (void *)(slot + SLAB_PREFIX_SIZE);
		*(void **)object = slab->free_list;
		slab->free_list = object;
	}

	slab_list_insert(&cache_slabs[cache_index], slab);
	return slab;
}

static struct slab *find_available_slab(uint16_t cache_index, vctx_t *ctx)
{
	for (struct slab *slab = cache_slabs[cache_index]; slab;
		 slab = slab->next)
		if (slab->ctx == ctx && slab->inuse < slab->object_count)
			return slab;
	return NULL;
}

static size_t slab_object_index(const struct slab *slab, const void *object)
{
	uintptr_t slot = (uintptr_t)object - SLAB_PREFIX_SIZE;
	uintptr_t first = (uintptr_t)slab + slab->objects_offset;
	if (slot < first)
		return SIZE_MAX;

	uintptr_t offset = slot - first;
	if (offset % slab->slot_size != 0)
		return SIZE_MAX;

	size_t index = offset / slab->slot_size;
	return index < slab->object_count ? index : SIZE_MAX;
}

static uint8_t slab_bit_is_set(const struct slab *slab, size_t index)
{
	return (slab->allocated[index / 64] & (1ULL << (index % 64))) != 0;
}

static void slab_set_bit(struct slab *slab, size_t index)
{
	slab->allocated[index / 64] |= 1ULL << (index % 64);
}

static void slab_clear_bit(struct slab *slab, size_t index)
{
	slab->allocated[index / 64] &= ~(1ULL << (index % 64));
}

static void *large_alloc(vctx_t *ctx, size_t size)
{
	size_t offset = (size_t)ALIGN_UP(sizeof(struct slab), SLAB_PREFIX_SIZE);
	if (size > SIZE_MAX - offset)
		return NULL;
	size_t bytes = offset + size;
	size_t pages = bytes / PAGE_SIZE + (bytes % PAGE_SIZE != 0);

	struct slab *slab = (struct slab *)valloc(ctx, pages, VALLOC_RW);
	if (!slab)
		return NULL;

	slab->magic = SLAB_MAGIC;
	slab->kind = SLAB_KIND_LARGE;
	slab->pages = pages;
	slab->objects_offset = (uint32_t)offset;
	slab->requested = size;
	slab->ctx = ctx;
	return (void *)((uintptr_t)slab + offset);
}

void heap_init(vctx_t *ctx)
{
	if (!ctx) {
		error("heap: cannot initialize without a virtual memory context\n");
		return;
	}
	if (heap_initialized) {
		warn("heap: allocator is already initialized\n");
		return;
	}

	memset(cache_slabs, 0, sizeof(cache_slabs));
	spinlock_init(&heap_lock);
	active_ctx = ctx;
	heap_initialized = 1;
}

void heap_switch_ctx(vctx_t *ctx)
{
	if (!ctx) {
		warn("heap: cannot switch to a NULL virtual memory context\n");
		return;
	}
	if (!heap_initialized) {
		warn("heap: cannot switch context before initialization\n");
		return;
	}

	spinlock_acquire(&heap_lock);
	active_ctx = ctx;
	spinlock_release(&heap_lock);
}

void *kmalloc(size_t size)
{
	if (size == 0)
		return NULL;
	if (!heap_initialized) {
		error("heap: allocation requested before initialization\n");
		return NULL;
	}

	spinlock_acquire(&heap_lock);
	vctx_t *ctx = active_ctx;
	if (!ctx) {
		spinlock_release(&heap_lock);
		error("heap: no active virtual memory context\n");
		return NULL;
	}

	if (size > SLAB_MAX_OBJECT_SIZE) {
		void *ptr = large_alloc(ctx, size);
		spinlock_release(&heap_lock);
		if (!ptr)
			warn("heap: failed to allocate %zu bytes\n", size);
		return ptr;
	}

	uint16_t cache_index = 0;
	while (cache_index < SLAB_CACHE_COUNT &&
		   cache_sizes[cache_index] < size)
		cache_index++;

	struct slab *slab = find_available_slab(cache_index, ctx);
	if (!slab)
		slab = slab_create(ctx, cache_index);
	if (!slab) {
		spinlock_release(&heap_lock);
		warn("heap: failed to allocate %zu bytes\n", size);
		return NULL;
	}

	void *object = slab->free_list;
	if (!object) {
		spinlock_release(&heap_lock);
		error("heap: empty freelist on an available slab\n");
		return NULL;
	}
	size_t index = slab_object_index(slab, object);
	if (index == SIZE_MAX || slab_bit_is_set(slab, index)) {
		spinlock_release(&heap_lock);
		error("heap: corrupt slab freelist\n");
		return NULL;
	}

	slab->free_list = *(void **)object;
	slab_set_bit(slab, index);
	slab->inuse++;
	*((size_t *)object - 2) = size;
	if (slab->inuse == slab->object_count)
		slab_list_remove(&cache_slabs[cache_index], slab);

	spinlock_release(&heap_lock);
	return object;
}

static size_t allocation_size(struct slab *slab, const void *ptr)
{
	if (slab->magic != SLAB_MAGIC)
		return 0;
	if (slab->kind == SLAB_KIND_LARGE)
		return (uintptr_t)ptr == (uintptr_t)slab + slab->objects_offset
				   ? slab->requested
				   : 0;
	if (slab->kind != SLAB_KIND_OBJECT ||
		slab->cache_index >= SLAB_CACHE_COUNT)
		return 0;

	size_t index = slab_object_index(slab, ptr);
	if (index == SIZE_MAX || !slab_bit_is_set(slab, index))
		return 0;
	return *((const size_t *)ptr - 2);
}

void kfree(void *ptr)
{
	if (!ptr)
		return;
	if (!heap_initialized) {
		error("heap: free requested before initialization\n");
		return;
	}

	spinlock_acquire(&heap_lock);
	struct slab *slab = (struct slab *)slab_page_base(ptr);
	if (slab->magic != SLAB_MAGIC) {
		spinlock_release(&heap_lock);
		warn("heap: invalid pointer passed to kfree (%p)\n", ptr);
		return;
	}

	if (slab->kind == SLAB_KIND_LARGE) {
		if ((uintptr_t)ptr != (uintptr_t)slab + slab->objects_offset) {
			spinlock_release(&heap_lock);
			warn("heap: invalid large allocation pointer (%p)\n", ptr);
			return;
		}
		vctx_t *ctx = slab->ctx;
		spinlock_release(&heap_lock);
		vfree(ctx, slab);
		return;
	}

	if (slab->kind != SLAB_KIND_OBJECT ||
		slab->cache_index >= SLAB_CACHE_COUNT) {
		spinlock_release(&heap_lock);
		warn("heap: invalid slab pointer (%p)\n", ptr);
		return;
	}

	size_t index = slab_object_index(slab, ptr);
	if (index == SIZE_MAX || !slab_bit_is_set(slab, index)) {
		spinlock_release(&heap_lock);
		warn("heap: invalid or already freed object (%p)\n", ptr);
		return;
	}

	uint8_t was_full = slab->inuse == slab->object_count;
	slab_clear_bit(slab, index);
	slab->inuse--;
	*(void **)ptr = slab->free_list;
	slab->free_list = ptr;
	if (was_full)
		slab_list_insert(&cache_slabs[slab->cache_index], slab);

	if (slab->inuse == 0) {
		uint8_t another_empty = 0;
		for (struct slab *other = cache_slabs[slab->cache_index]; other;
			 other = other->next) {
			if (other != slab && other->ctx == slab->ctx &&
				other->inuse == 0) {
				another_empty = 1;
				break;
			}
		}
		if (another_empty) {
			slab_list_remove(&cache_slabs[slab->cache_index], slab);
			vctx_t *ctx = slab->ctx;
			spinlock_release(&heap_lock);
			vfree(ctx, slab);
			return;
		}
	}

	spinlock_release(&heap_lock);
}

void *krealloc(void *ptr, size_t size)
{
	if (!ptr)
		return kmalloc(size);
	if (size == 0) {
		kfree(ptr);
		return NULL;
	}
	if (!heap_initialized) {
		error("heap: reallocation requested before initialization\n");
		return NULL;
	}

	spinlock_acquire(&heap_lock);
	struct slab *slab = (struct slab *)slab_page_base(ptr);
	size_t old_size = allocation_size(slab, ptr);
	spinlock_release(&heap_lock);
	if (old_size == 0) {
		warn("heap: invalid pointer passed to krealloc (%p)\n", ptr);
		return NULL;
	}

	void *new_ptr = kmalloc(size);
	if (!new_ptr)
		return NULL;
	memcpy(new_ptr, ptr, old_size < size ? old_size : size);
	kfree(ptr);
	return new_ptr;
}
