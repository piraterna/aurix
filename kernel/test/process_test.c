/*********************************************************************************/
/* Module Name:  process_test.c */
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

#include <lib/string.h>
#include <sys/elf.h>
#include <sys/process.h>
#include <test/test.h>

#include <stdint.h>

static uint8_t test_elf_image[8192];

static void build_test_elf(void)
{
	elf64_header_t *header = (elf64_header_t *)test_elf_image;
	elf64_program_header_t *program =
		(elf64_program_header_t *)(test_elf_image + 64);

	memset(test_elf_image, 0, sizeof(test_elf_image));
	header->ident[0] = ELF_MAGIC0;
	header->ident[1] = ELF_MAGIC1;
	header->ident[2] = ELF_MAGIC2;
	header->ident[3] = ELF_MAGIC3;
	header->ident[4] = ELF_CLASS64;
	header->ident[5] = ELF_DATA_LSB;
	header->ident[6] = 1;
	header->type = ELF_TYPE_EXEC;
	header->machine = ELF_MACHINE_X86_64;
	header->version = 1;
	header->entry = 0x400000;
	header->phoff = 64;
	header->ehsize = sizeof(*header);
	header->phentsize = sizeof(*program);
	header->phnum = 1;

	program->type = ELF_PROGRAM_LOAD;
	program->flags = ELF_FLAG_READ | ELF_FLAG_EXEC;
	program->offset = 4096;
	program->vaddr = 0x400000;
	program->filesz = 1;
	program->memsz = 4096;
	program->align = 4096;
	test_elf_image[4096] = 0xc3;
}

static void process_manager_test(void)
{
	struct process *init = process_manager_init_process();
	TEST_ASSERT(init != NULL);
	TEST_ASSERT(init->pid == 1);

	build_test_elf();
	struct process *process =
		process_create_elf(init, test_elf_image, sizeof(test_elf_image),
						   NULL, NULL);
	TEST_ASSERT(process != NULL);
	TEST_ASSERT(process->main_thread != NULL);
	TEST_ASSERT(process->address_space != NULL);
	TEST_ASSERT(process->state == PROCESS_STATE_RUNNING);

	TEST_ASSERT(process_signal_send(process, 15));
	TEST_ASSERT(process_signal_pending(process, 15));
	TEST_ASSERT(process_signal_clear(process, 15));
	TEST_ASSERT(!process_signal_pending(process, 15));

	struct process *child =
		process_clone(process, 0, 0, 0, 0);
	TEST_ASSERT(child != NULL);
	TEST_ASSERT(child->pid != process->pid);
	TEST_ASSERT(child->tgid == child->pid);
	TEST_ASSERT(child->address_space != process->address_space);

	pid_t child_pid = child->pid;
	process_exit(child, 7);
	uint32_t status = 0;
	TEST_ASSERT(process_wait(process, child_pid, &status, 0) == child_pid);
	TEST_ASSERT(status == 7);

	pid_t process_pid = process->pid;
	process_exit(process, 0);
	TEST_ASSERT(process_wait(init, process_pid, &status, 0) == process_pid);
	TEST_ASSERT(status == 0);
}

void process_tests_run(void)
{
	test_run("process manager", process_manager_test);
}

#endif
