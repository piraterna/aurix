/*********************************************************************************/
/* Module Name:  elf.c */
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
#include <sys/elf.h>

#include <stdbool.h>
#include <stdint.h>

#define ELF_LOAD_BIAS 0x400000ULL
#define ELF_LOAD_MAX_SEGMENTS 1024

static bool elf64_range_valid(uint64_t start, uint64_t size)
{
	return size != 0 && start <= UINT64_MAX - (size - 1);
}

static bool elf64_user_range_valid(uint64_t start, uint64_t size)
{
	if (!elf64_range_valid(start, size))
		return false;
	uint64_t end = start + size - 1;
	return end < 0x0000800000000000ULL;
}

bool elf64_load(const void *image, size_t size, pagetable *pagemap,
				uint64_t *entry_out)
{
	if (!image || !pagemap || !entry_out ||
		size < sizeof(elf64_header_t))
		return false;

	const elf64_header_t *header = image;
	if (header->ident[0] != ELF_MAGIC0 ||
		header->ident[1] != ELF_MAGIC1 ||
		header->ident[2] != ELF_MAGIC2 ||
		header->ident[3] != ELF_MAGIC3 ||
		header->ident[4] != ELF_CLASS64 ||
		header->ident[5] != ELF_DATA_LSB ||
		header->ident[6] != 1 ||
		header->version != 1 ||
		header->machine != ELF_MACHINE_X86_64 ||
		(header->type != ELF_TYPE_EXEC && header->type != ELF_TYPE_DYN) ||
		header->ehsize < sizeof(*header) ||
		header->phentsize < sizeof(elf64_program_header_t) ||
		header->phnum > ELF_LOAD_MAX_SEGMENTS)
		return false;

	if (!elf64_range_valid(header->phoff,
						   (uint64_t)header->phnum *
							   header->phentsize) ||
		header->phoff + (uint64_t)header->phnum * header->phentsize > size)
		return false;

	uint64_t load_bias =
		header->type == ELF_TYPE_DYN ? ELF_LOAD_BIAS : 0;
	uint64_t load_start = UINT64_MAX;
	uint64_t load_end = 0;
	const elf64_program_header_t *program =
		(const elf64_program_header_t *)((const uint8_t *)image +
										 header->phoff);

	for (uint16_t i = 0; i < header->phnum; i++) {
		const elf64_program_header_t *segment =
			(const elf64_program_header_t *)(
				(const uint8_t *)program + (uint64_t)i * header->phentsize);
		if (segment->type != ELF_PROGRAM_LOAD)
			continue;
		if (segment->filesz > segment->memsz ||
			!elf64_range_valid(segment->offset, segment->filesz) ||
			segment->offset + segment->filesz > size ||
			!elf64_range_valid(segment->vaddr, segment->memsz) ||
			(segment->align != 0 && segment->align != 1 &&
			 (segment->align & (segment->align - 1))))
			return false;

		uint64_t segment_start = segment->vaddr + load_bias;
		uint64_t segment_end = segment_start + segment->memsz;
		if (!elf64_user_range_valid(segment_start, segment->memsz))
			return false;
		if (segment_start < load_start)
			load_start = segment_start;
		if (segment_end > load_end)
			load_end = segment_end;
	}

	(void)load_start;
	(void)load_end;

	for (uint16_t i = 0; i < header->phnum; i++) {
		const elf64_program_header_t *segment =
			(const elf64_program_header_t *)(
				(const uint8_t *)program + (uint64_t)i * header->phentsize);
		if (segment->type != ELF_PROGRAM_LOAD || segment->memsz == 0)
			continue;

		uint64_t segment_vaddr = segment->vaddr + load_bias;
		uint64_t segment_align = segment->align;
		if (segment_align < PAGE_SIZE)
			segment_align = PAGE_SIZE;
		uint64_t aligned_vaddr =
			segment_vaddr & ~(segment_align - 1);
		uint64_t page_offset = segment_vaddr - aligned_vaddr;
		uint64_t mapped_size =
			ALIGN_UP(page_offset + segment->memsz, PAGE_SIZE);
		uint64_t pages = mapped_size / PAGE_SIZE;
		uintptr_t physical = (uintptr_t)palloc(pages);
		if (!physical)
			return false;

		uint64_t flags = VMM_PRESENT | VMM_USER;
		if (segment->flags & ELF_FLAG_WRITE)
			flags |= VMM_WRITABLE;
		if (!(segment->flags & ELF_FLAG_EXEC))
			flags |= VMM_NX;

		if (!map_pages(pagemap, aligned_vaddr, physical, mapped_size, flags)) {
			pfree((void *)physical, pages);
			return false;
		}

		void *mapping = (void *)PHYS_TO_VIRT(physical);
		memset(mapping, 0, mapped_size);
		memcpy((uint8_t *)mapping + page_offset,
			   (const uint8_t *)image + segment->offset, segment->filesz);

		if (segment->flags & ELF_FLAG_EXEC)
			(void)0;
	}

	if (!elf64_user_range_valid(header->entry + load_bias, 1))
		return false;
	*entry_out = header->entry + load_bias;
	return true;
}
