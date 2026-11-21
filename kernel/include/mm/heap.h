/*********************************************************************************/
/* Module Name:  heap.h */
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

#ifndef _MM_HEAP_H
#define _MM_HEAP_H

#include <stddef.h>
#include <mm/vmm.h>

#define SLAB_MAGIC 0x534c5542U
#define SLAB_KIND_OBJECT 1U
#define SLAB_KIND_LARGE 2U
#define SLAB_PREFIX_SIZE 16U
#define SLAB_BITMAP_WORDS 4
#define SLAB_CACHE_COUNT 8
#define SLAB_MAX_OBJECT_SIZE 2048U

static const size_t cache_sizes[SLAB_CACHE_COUNT] = {
	16, 32, 64, 128, 256, 512, 1024, 2048
};

struct slab {
	uint32_t magic;
	uint16_t kind;
	uint16_t cache_index;
	uint16_t object_count;
	uint16_t inuse;
	size_t pages;
	uint32_t objects_offset;
	uint32_t slot_size;
	size_t requested;
	vctx_t *ctx;
	void *free_list;
	struct slab *prev;
	struct slab *next;
	uint64_t allocated[SLAB_BITMAP_WORDS];
};

void heap_init(vctx_t *ctx);
void heap_switch_ctx(vctx_t *ctx);

void *kmalloc(size_t size);
void kfree(void *ptr);
void *krealloc(void *ptr, size_t size);

#endif /* _MM_HEAP_H */