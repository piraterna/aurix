/*********************************************************************************/
/* Module Name:  pmm_test.c */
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

#include <test/test.h>

#include <mm/pmm.h>

#include <aurix.h>
#include <lib/string.h>

static void check_zeroed(void *phys, size_t pages)
{
	uint8_t *virt = (uint8_t *)PHYS_TO_VIRT(phys);
	size_t bytes = pages * PAGE_SIZE;

	for (size_t i = 0; i < bytes; i++)
		TEST_ASSERT(virt[i] == 0);
}

static void test_allocation(size_t pages)
{
	uint64_t free_before = pmm_free_pages();
	void *phys = palloc(pages);

	TEST_ASSERT(phys != NULL);
	TEST_ASSERT(((uintptr_t)phys & (PAGE_SIZE - 1)) == 0);
	TEST_ASSERT(pmm_free_pages() == free_before - pages);
	check_zeroed(phys, pages);

	memset((void *)PHYS_TO_VIRT(phys), 0xa5, pages * PAGE_SIZE);
	pfree(phys, pages);
	TEST_ASSERT(pmm_free_pages() == free_before);

	pfree(phys, pages);
	TEST_ASSERT(pmm_free_pages() == free_before);

	phys = palloc(pages);
	TEST_ASSERT(phys != NULL);
	check_zeroed(phys, pages);
	pfree(phys, pages);
	TEST_ASSERT(pmm_free_pages() == free_before);
}

static void test_single_page_allocation(void)
{
	test_allocation(1);
}

static void test_non_power_of_two_allocation(void)
{
	test_allocation(3);
}

static void test_multi_page_allocation(void)
{
	test_allocation(8);
}

void pmm_tests_run(void)
{
	test_run("PMM single-page allocation", test_single_page_allocation);
	test_run("PMM non-power-of-two allocation", test_non_power_of_two_allocation);
	test_run("PMM multi-page allocation", test_multi_page_allocation);
}

#endif
