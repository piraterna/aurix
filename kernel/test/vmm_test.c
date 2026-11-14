/*********************************************************************************/
/* Module Name:  vmm_test.c */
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

#include <config.h>

#ifdef CONFIG_COMPILE_TESTS

#include <mm/pmm.h>
#include <mm/vmm.h>
#include <test/test.h>

static void test_mapping_and_ownership(void)
{
	uint64_t free_before = pmm_free_pages();
	pagetable *pm = create_pagemap();
	TEST_ASSERT(pm != NULL);

	vctx_t *ctx = vinit(pm, 0x40000000);
	TEST_ASSERT(ctx != NULL);

	void *addr = valloc(ctx, 3, VALLOC_RW);
	TEST_ASSERT(addr != NULL);
	TEST_ASSERT(vget_phys(pm, (uintptr_t)addr) != 0);
	TEST_ASSERT(vget_phys(pm, (uintptr_t)addr + 2 * PAGE_SIZE) ==
				vget_phys(pm, (uintptr_t)addr) + 2 * PAGE_SIZE);
	TEST_ASSERT((vget_flags(pm, (uintptr_t)addr) &
				 (VMM_PRESENT | VMM_WRITABLE)) ==
				(VMM_PRESENT | VMM_WRITABLE));

	vctx_t *collision_ctx = vinit(pm, (uintptr_t)addr);
	TEST_ASSERT(collision_ctx != NULL);
	TEST_ASSERT(vallocatv(collision_ctx, (uintptr_t)addr, 1, VALLOC_RW) == NULL);
	TEST_ASSERT(vget_flags(pm, (uintptr_t)addr) & VMM_PRESENT);
	vdestroy(collision_ctx);

	vfree(ctx, addr);
	TEST_ASSERT(vget_flags(pm, (uintptr_t)addr) == 0);
	vdestroy(ctx);
	destroy_pagemap(pm);
	TEST_ASSERT(pmm_free_pages() == free_before);
}

static void test_region_splitting_and_reservation(void)
{
	uint64_t free_before = pmm_free_pages();
	pagetable *pm = create_pagemap();
	TEST_ASSERT(pm != NULL);
	vctx_t *ctx = vinit(pm, 0x50000000);
	TEST_ASSERT(ctx != NULL);

	void *addr = vallocatv(ctx, 0x50000000, 3, VALLOC_RW);
	TEST_ASSERT(addr != NULL);
	vfree_range(ctx, (uintptr_t)addr + PAGE_SIZE, 1);
	TEST_ASSERT(vget_flags(pm, (uintptr_t)addr) & VMM_PRESENT);
	TEST_ASSERT(vget_flags(pm, (uintptr_t)addr + PAGE_SIZE) == 0);
	TEST_ASSERT(vget_flags(pm, (uintptr_t)addr + 2 * PAGE_SIZE) & VMM_PRESENT);
	vfree_range(ctx, (uintptr_t)addr, 1);
	vfree(ctx, (void *)((uintptr_t)addr + 2 * PAGE_SIZE));

	void *reserved = vreserve(ctx, 0x51000000, 2, VALLOC_RW);
	TEST_ASSERT(reserved != NULL);
	TEST_ASSERT(vget_flags(pm, (uintptr_t)reserved) == 0);
	vfree(ctx, reserved);

	vdestroy(ctx);
	destroy_pagemap(pm);
	TEST_ASSERT(pmm_free_pages() == free_before);
}

static void test_external_physical_mapping(void)
{
	uint64_t free_before = pmm_free_pages();
	pagetable *pm = create_pagemap();
	TEST_ASSERT(pm != NULL);
	vctx_t *ctx = vinit(pm, 0x60000000);
	TEST_ASSERT(ctx != NULL);

	void *phys = palloc(2);
	TEST_ASSERT(phys != NULL);
	void *addr = vadd(ctx, 0x60000000, (uintptr_t)phys, 2, VALLOC_RW);
	TEST_ASSERT(addr != NULL);
	TEST_ASSERT(vget_phys(pm, (uintptr_t)addr) == (uintptr_t)phys);

	vfree(ctx, addr);
	pfree(phys, 2);
	vdestroy(ctx);
	destroy_pagemap(pm);
	TEST_ASSERT(pmm_free_pages() == free_before);
}

void vmm_tests_run(void)
{
	test_run("VMM mapping and ownership", test_mapping_and_ownership);
	test_run("VMM region splitting", test_region_splitting_and_reservation);
	test_run("VMM external physical mapping", test_external_physical_mapping);
}

#endif
