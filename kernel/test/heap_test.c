/*********************************************************************************/
/* Module Name:  heap_test.c */
/* Project:      AurixOS */
/*                                                                               */
/* Copyright (c) 2024-2026 Jozef Nagy */
/*                                                                               */
/* This source is subject to the MIT License. */
/* See License.txt in the root of this repository. */
/* All other rights reserved. */
/*********************************************************************************/

#include <config.h>

#ifdef CONFIG_COMPILE_TESTS

#include <mm/heap.h>
#include <test/test.h>

#include <stdint.h>

static void test_slab_classes(void)
{
	static const size_t sizes[] = { 1, 16, 17, 128, 1024, 2048 };
	void *objects[sizeof(sizes) / sizeof(sizes[0])];

	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		objects[i] = kmalloc(sizes[i]);
		TEST_ASSERT(objects[i] != NULL);
		TEST_ASSERT(((uintptr_t)objects[i] & 15) == 0);
		((uint8_t *)objects[i])[sizes[i] - 1] = (uint8_t)(i + 1);
	}
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		TEST_ASSERT(((uint8_t *)objects[i])[sizes[i] - 1] == (uint8_t)(i + 1));
		kfree(objects[i]);
	}
	kfree(NULL);
	TEST_ASSERT(kmalloc(0) == NULL);
}

static void test_slab_exhaustion_and_reuse(void)
{
	void *objects[160];
	for (size_t i = 0; i < sizeof(objects) / sizeof(objects[0]); i++) {
		objects[i] = kmalloc(16);
		TEST_ASSERT(objects[i] != NULL);
		*(uint64_t *)objects[i] = i;
	}
	for (size_t i = 0; i < sizeof(objects) / sizeof(objects[0]); i++)
		TEST_ASSERT(*(uint64_t *)objects[i] == i);
	for (size_t i = sizeof(objects) / sizeof(objects[0]); i > 0; i--)
		kfree(objects[i - 1]);

	void *reused = kmalloc(16);
	TEST_ASSERT(reused != NULL);
	kfree(reused);
}

static void test_large_allocations_and_realloc(void)
{
	size_t old_size = 2049;
	void *ptr = kmalloc(old_size);
	TEST_ASSERT(ptr != NULL);
	for (size_t i = 0; i < old_size; i++)
		((uint8_t *)ptr)[i] = (uint8_t)i;

	ptr = krealloc(ptr, 8193);
	TEST_ASSERT(ptr != NULL);
	for (size_t i = 0; i < old_size; i++)
		TEST_ASSERT(((uint8_t *)ptr)[i] == (uint8_t)i);
	for (size_t i = old_size; i < 8193; i++)
		((uint8_t *)ptr)[i] = 0xa5;

	ptr = krealloc(ptr, 64);
	TEST_ASSERT(ptr != NULL);
	for (size_t i = 0; i < 64; i++)
		TEST_ASSERT(((uint8_t *)ptr)[i] == (uint8_t)i);
	kfree(ptr);
}

void heap_tests_run(void)
{
	test_run("SLUB object cache allocation", test_slab_classes);
	test_run("SLUB slab exhaustion and reuse", test_slab_exhaustion_and_reuse);
	test_run("SLUB large allocation and realloc", test_large_allocations_and_realloc);
}

#endif
