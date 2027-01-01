/*********************************************************************************/
/* Module Name:  test.c */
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

#include <debug/log.h>
#include <sys/panic.h>
#include <test/test.h>

void pmm_tests_run(void);
void vmm_tests_run(void);
void heap_tests_run(void);
void process_tests_run(void);
void scheduler_tests_run(void);
void device_tests_run(void);

void test_run(const char *name, test_fn_t fn)
{
	info("Running test: %s...", name);
	fn();
}

void test_fail(const char *expression, const char *file, unsigned int line)
{
	kpanicf(NULL, "Test assertion failed: %s (%s:%u)", expression, file, line);
}

void kernel_tests_run(void)
{
	pmm_tests_run();
	vmm_tests_run();
	heap_tests_run();
	device_tests_run();
	process_tests_run();
	scheduler_tests_run();
}

#endif
