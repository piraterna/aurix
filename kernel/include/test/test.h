/*********************************************************************************/
/* Module Name:  test.h */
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

#ifndef _TEST_TEST_H
#define _TEST_TEST_H

#include <config.h>

#ifdef CONFIG_COMPILE_TESTS
typedef void (*test_fn_t)(void);

void test_run(const char *name, test_fn_t fn);
__attribute__((noreturn)) void test_fail(const char *expression,
										 const char *file, unsigned int line);

#define TEST_ASSERT(expression)                                           \
	do {                                                                  \
		if (!(expression))                                                \
			test_fail(#expression, __FILE__, __LINE__);                   \
	} while (0)

void kernel_tests_run(void);
#endif

#endif
