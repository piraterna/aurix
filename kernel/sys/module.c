/*********************************************************************************/
/* Module Name:  module.c */
/* Project:      AurixOS */
/*                                                                               */
/* Copyright (c) 2024-2026 Jozef Nagy */
/*                                                                               */
/* This source is subject to the MIT License. */
/* See License.txt in the root of this repository. */
/* All other rights reserved. */
/*********************************************************************************/

#include <aurix.h>
#include <aurix/axapi.h>
#include <aurix/sys/aurix/mod.h>
#include <boot/axprot.h>
#include <lib/align.h>
#include <lib/string.h>
#include <mm/vmm.h>
#include <sys/elf.h>
#include <sys/module.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MODULE_MAX_IMAGE_SIZE (64U * 1024U * 1024U)
#define MODULE_MAX_PHDRS 128

#define MODULE_ELF_PROGRAM_DYNAMIC 2
#define MODULE_ELF_PROGRAM_INTERP 3
#define MODULE_ELF_PROGRAM_TLS 7
#define MODULE_ELF_SECTION_PROGBITS 1
#define MODULE_ELF_SECTION_STRTAB 3
#define MODULE_ELF_SECTION_ALLOC 2
#define MODULE_ELF_PF_WRITE 2
#define MODULE_ELF_PF_EXEC 1

#define MODULE_ELF_DYN_NULL 0
#define MODULE_ELF_DYN_NEEDED 1
#define MODULE_ELF_DYN_RELA 7
#define MODULE_ELF_DYN_RELASZ 8
#define MODULE_ELF_DYN_RELAENT 9
#define MODULE_ELF_DYN_REL 17
#define MODULE_ELF_DYN_RELSZ 18
#define MODULE_ELF_DYN_RELENT 19
#define MODULE_ELF_DYN_JMPREL 23
#define MODULE_ELF_DYN_RELRSZ 35
#define MODULE_ELF_DYN_RELR 36
#define MODULE_ELF_DYN_RELRENT 37

#define MODULE_ELF_R_X86_64_NONE 0
#define MODULE_ELF_R_X86_64_RELATIVE 8

struct module_elf64_section_header {
	uint32_t name;
	uint32_t type;
	uint64_t flags;
	uint64_t addr;
	uint64_t offset;
	uint64_t size;
	uint32_t link;
	uint32_t info;
	uint64_t addralign;
	uint64_t entsize;
} __attribute__((packed));

struct module_elf64_dynamic {
	int64_t tag;
	uint64_t value;
} __attribute__((packed));

struct module_elf64_rela {
	uint64_t offset;
	uint64_t info;
	int64_t addend;
} __attribute__((packed));

extern const uint8_t __axapi_exports_start[];
extern const uint8_t __axapi_exports_end[];

static bool module_range_valid(uint64_t start, uint64_t size)
{
	return size != 0 && start <= UINT64_MAX - size;
}

static bool module_image_address(uintptr_t base, uint64_t min_vaddr,
								 uint64_t image_size, uint64_t vaddr,
								 size_t size, uintptr_t *address_out)
{
	if (vaddr < min_vaddr || vaddr - min_vaddr > image_size ||
		size > image_size - (vaddr - min_vaddr) ||
		base > UINTPTR_MAX - (vaddr - min_vaddr))
		return false;
	*address_out = base + (vaddr - min_vaddr);
	return true;
}

static bool module_loaded_range_valid(uintptr_t base, size_t image_size,
									 uintptr_t address, size_t size)
{
	if (address < base || address - base > image_size)
		return false;
	return size <= image_size - (address - base);
}

static bool module_range_has_flags(const elf64_program_header_t *programs,
								   uint16_t program_count, uintptr_t base,
								   uint64_t min_vaddr, uintptr_t address,
								   size_t size, uint32_t required_flags);

static bool module_string_valid(const elf64_program_header_t *programs,
								uint16_t program_count, uintptr_t base,
								uint64_t min_vaddr, size_t image_size,
								const char *string)
{
	if (!string ||
		!module_loaded_range_valid(base, image_size, (uintptr_t)string, 1))
		return false;

	size_t remaining = image_size - ((uintptr_t)string - base);
	for (size_t i = 0; i < remaining; i++) {
		if (string[i] == '\0')
			return module_range_has_flags(
				programs, program_count, base, min_vaddr,
				(uintptr_t)string, i + 1, 0);
	}
	return false;
}

static bool module_range_has_flags(const elf64_program_header_t *programs,
								   uint16_t program_count, uintptr_t base,
								   uint64_t min_vaddr, uintptr_t address,
								   size_t size, uint32_t required_flags)
{
	for (uint16_t i = 0; i < program_count; i++) {
		const elf64_program_header_t *program =
			(const elf64_program_header_t *)((const uint8_t *)programs +
											 (uint64_t)i *
												 sizeof(*program));
		if (program->type != ELF_PROGRAM_LOAD ||
			(program->flags & required_flags) != required_flags)
			continue;

		uintptr_t start;
		if (!module_image_address(base, min_vaddr, UINT64_MAX,
								  program->vaddr, 0, &start))
			continue;
		if (address >= start && address - start <= program->memsz &&
			size <= program->memsz - (address - start))
			return true;
	}
	return false;
}

static uintptr_t module_export_lookup(const char *name)
{
	uintptr_t start = (uintptr_t)__axapi_exports_start;
	uintptr_t end = (uintptr_t)__axapi_exports_end;
	if (end < start || (end - start) % sizeof(struct axapi_export) != 0)
		return 0;

	const struct axapi_export *exports =
		(const struct axapi_export *)start;
	size_t count = (end - start) / sizeof(*exports);
	for (size_t i = 0; i < count; i++)
		if (exports[i].name && streq(exports[i].name, name))
			return exports[i].addr;
	return 0;
}

static bool module_apply_relocations(uintptr_t base, uint64_t min_vaddr,
									 uint64_t image_size,
									 const elf64_program_header_t *programs,
									 uint16_t program_count,
									 const char **error_out)
{
	const elf64_program_header_t *dynamic_program = NULL;
	for (uint16_t i = 0; i < program_count; i++) {
		const elf64_program_header_t *program =
			(const elf64_program_header_t *)((const uint8_t *)programs +
											 (uint64_t)i *
												 sizeof(*program));
		if (program->type == MODULE_ELF_PROGRAM_DYNAMIC) {
			if (dynamic_program) {
				*error_out = "multiple dynamic segments";
				return false;
			}
			dynamic_program = program;
		}
	}
	if (!dynamic_program) {
		*error_out = "module has no dynamic segment";
		return false;
	}

	uintptr_t dynamic_address;
	if (dynamic_program->memsz == 0 ||
		dynamic_program->filesz > dynamic_program->memsz ||
		dynamic_program->memsz % sizeof(struct module_elf64_dynamic) != 0 ||
		!module_image_address(base, min_vaddr, image_size,
							  dynamic_program->vaddr,
							  dynamic_program->memsz,
							  &dynamic_address) ||
		!module_range_has_flags(programs, program_count, base, min_vaddr,
								dynamic_address,
								dynamic_program->memsz, 0)) {
		*error_out = "invalid dynamic segment";
		return false;
	}

	const struct module_elf64_dynamic *dynamic =
		(const struct module_elf64_dynamic *)dynamic_address;
	uint64_t rela_vaddr = 0;
	uint64_t rela_size = 0;
	uint64_t rela_entry_size = 0;
	bool terminated = false;
	size_t dynamic_count =
		dynamic_program->memsz / sizeof(*dynamic);
	for (size_t i = 0; i < dynamic_count; i++) {
		switch (dynamic[i].tag) {
		case MODULE_ELF_DYN_NULL:
			terminated = true;
			i = dynamic_count;
			break;
		case MODULE_ELF_DYN_RELA:
			rela_vaddr = dynamic[i].value;
			break;
		case MODULE_ELF_DYN_RELASZ:
			rela_size = dynamic[i].value;
			break;
		case MODULE_ELF_DYN_RELAENT:
			rela_entry_size = dynamic[i].value;
			break;
		case MODULE_ELF_DYN_NEEDED:
		case MODULE_ELF_DYN_JMPREL:
		case MODULE_ELF_DYN_REL:
		case MODULE_ELF_DYN_RELSZ:
		case MODULE_ELF_DYN_RELENT:
		case MODULE_ELF_DYN_RELRSZ:
		case MODULE_ELF_DYN_RELR:
		case MODULE_ELF_DYN_RELRENT:
			*error_out = "unsupported dynamic dependency or relocation";
			return false;
		default:
			break;
		}
	}
	if (!terminated) {
		*error_out = "unterminated dynamic segment";
		return false;
	}
	if (rela_size == 0) {
		if (rela_vaddr == 0 && rela_entry_size == 0)
			return true;
		*error_out = "inconsistent relocation metadata";
		return false;
	}
	if (rela_entry_size != sizeof(struct module_elf64_rela) ||
		rela_size % rela_entry_size != 0) {
		*error_out = "invalid relocation table";
		return false;
	}

	uintptr_t rela_address;
	if (!module_image_address(base, min_vaddr, image_size, rela_vaddr,
							  rela_size, &rela_address) ||
		!module_range_has_flags(programs, program_count, base, min_vaddr,
								rela_address, rela_size, 0)) {
		*error_out = "relocation table outside module image";
		return false;
	}

	const struct module_elf64_rela *relocations =
		(const struct module_elf64_rela *)rela_address;
	size_t relocation_count = rela_size / sizeof(*relocations);
	for (size_t i = 0; i < relocation_count; i++) {
		uint32_t type = (uint32_t)relocations[i].info;
		uint32_t symbol = (uint32_t)(relocations[i].info >> 32);
		if (type == MODULE_ELF_R_X86_64_NONE)
			continue;
		if (type != MODULE_ELF_R_X86_64_RELATIVE || symbol != 0 ||
			relocations[i].addend < 0) {
			*error_out = "unsupported ELF relocation";
			return false;
		}

		uintptr_t target;
		uintptr_t value;
		if (!module_image_address(base, min_vaddr, image_size,
								  relocations[i].offset,
								  sizeof(uintptr_t), &target) ||
			!module_image_address(base, min_vaddr, image_size,
								  (uint64_t)relocations[i].addend, 1,
								  &value) ||
			!module_range_has_flags(programs, program_count, base,
									min_vaddr, target,
									sizeof(uintptr_t), 0)) {
			*error_out = "relocation outside module image";
			return false;
		}
		*(uintptr_t *)target = value;
	}
	return true;
}

static bool module_find_section(const uint8_t *image, size_t image_size,
								const elf64_header_t *header,
								const char *name,
								struct module_elf64_section_header *out)
{
	if (header->shentsize != sizeof(*out) || header->shnum == 0 ||
		header->shstrndx >= header->shnum ||
		!module_range_valid(
			header->shoff,
			(uint64_t)header->shnum * header->shentsize) ||
		header->shoff + (uint64_t)header->shnum * header->shentsize >
			image_size)
		return false;

	const struct module_elf64_section_header *sections =
		(const struct module_elf64_section_header *)(image + header->shoff);
	const struct module_elf64_section_header *strings =
		(const struct module_elf64_section_header *)(
			(const uint8_t *)sections +
			(uint64_t)header->shstrndx * header->shentsize);
	if (strings->type != MODULE_ELF_SECTION_STRTAB ||
		strings->offset > image_size ||
		strings->size > image_size - strings->offset)
		return false;

	const char *string_table = (const char *)image + strings->offset;
	for (uint16_t i = 0; i < header->shnum; i++) {
		const struct module_elf64_section_header *section =
			(const struct module_elf64_section_header *)(
				(const uint8_t *)sections +
				(uint64_t)i * header->shentsize);
		if (section->name >= strings->size)
			continue;
		const char *section_name = string_table + section->name;
		size_t name_remaining = strings->size - section->name;
		size_t j = 0;
		while (j < name_remaining && section_name[j] != '\0')
			j++;
		if (j == name_remaining || strlen(name) != j ||
			memcmp(section_name, name, j) != 0)
			continue;
		*out = *section;
		return true;
	}
	return false;
}

static bool module_resolve_imports(
	uintptr_t base, uint64_t min_vaddr, uint64_t image_size,
	const elf64_program_header_t *programs, uint16_t program_count,
	const struct module_elf64_section_header *imports_section,
	const char **error_out, char *missing_symbol_out,
	size_t missing_symbol_capacity)
{
	if (imports_section->type != MODULE_ELF_SECTION_PROGBITS ||
		!(imports_section->flags & MODULE_ELF_SECTION_ALLOC)) {
		*error_out = "invalid import section";
		return false;
	}
	if (imports_section->size % sizeof(struct axapi_import) != 0) {
		*error_out = "malformed import table";
		return false;
	}
	if (imports_section->size == 0)
		return true;

	uintptr_t imports_address;
	if (!module_image_address(base, min_vaddr, image_size,
							  imports_section->addr,
							  imports_section->size,
							  &imports_address) ||
		!module_range_has_flags(programs, program_count, base, min_vaddr,
								imports_address, imports_section->size, 0)) {
		*error_out = "import table outside module image";
		return false;
	}

	const struct axapi_import *imports =
		(const struct axapi_import *)imports_address;
	size_t import_count = imports_section->size / sizeof(*imports);
	for (size_t i = 0; i < import_count; i++) {
		uintptr_t target_address = (uintptr_t)imports[i].target;
		if (!module_string_valid(programs, program_count, base, min_vaddr,
								 image_size, imports[i].name) ||
			imports[i].name[0] == '\0' ||
			!module_loaded_range_valid(base, image_size, target_address,
									   sizeof(uintptr_t)) ||
			!module_range_has_flags(programs, program_count, base, min_vaddr,
									target_address, sizeof(uintptr_t),
									MODULE_ELF_PF_WRITE)) {
			*error_out = "invalid import record";
			return false;
		}

		uintptr_t address = module_export_lookup(imports[i].name);
		if (!address) {
			size_t length = 0;
			while (length + 1 < missing_symbol_capacity &&
				   imports[i].name[length] != '\0')
				length++;
			memcpy(missing_symbol_out, imports[i].name, length);
			missing_symbol_out[length] = '\0';
			*error_out = "unresolved kernel import";
			return false;
		}
		*imports[i].target = address;
	}
	return true;
}

static bool module_apply_page_permissions(uintptr_t base,
										 const uint8_t *page_flags,
										 size_t page_count)
{
	for (size_t i = 0; i < page_count; i++) {
		uintptr_t address = base + i * PAGE_SIZE;
		uintptr_t physical = vget_phys(NULL, address);
		if (!physical)
			return false;

		uint64_t flags = VMM_PRESENT;
		if (page_flags[i] & MODULE_ELF_PF_WRITE)
			flags |= VMM_WRITABLE;
		if (!(page_flags[i] & MODULE_ELF_PF_EXEC))
			flags |= VMM_NX;
		if (!map_page(NULL, address, physical, flags))
			return false;
	}
	return true;
}

bool module_loader_load_image(const void *image, size_t image_size,
							  struct axmod_info **module_info_out,
							  uintptr_t *module_base_out,
							  const char **error_out,
							  char *missing_symbol_out,
							  size_t missing_symbol_capacity)
{
	const uint8_t *image_data = (const uint8_t *)image;
	if (!image_data || image_size < sizeof(elf64_header_t) ||
		image_size > MODULE_MAX_IMAGE_SIZE) {
		*error_out = "invalid module image size";
		return false;
	}

	const elf64_header_t *header = (const elf64_header_t *)image_data;
	if (header->ident[0] != ELF_MAGIC0 ||
		header->ident[1] != ELF_MAGIC1 ||
		header->ident[2] != ELF_MAGIC2 ||
		header->ident[3] != ELF_MAGIC3 ||
		header->ident[4] != ELF_CLASS64 ||
		header->ident[5] != ELF_DATA_LSB ||
		header->ident[6] != 1 || header->type != ELF_TYPE_DYN ||
		header->machine != ELF_MACHINE_X86_64 || header->version != 1 ||
		header->ehsize < sizeof(*header) ||
		header->phentsize != sizeof(elf64_program_header_t) ||
		header->phnum == 0 || header->phnum > MODULE_MAX_PHDRS ||
		!module_range_valid(header->phoff,
							(uint64_t)header->phnum * header->phentsize) ||
		header->phoff + (uint64_t)header->phnum * header->phentsize >
			image_size) {
		*error_out = "unsupported or malformed ELF module";
		return false;
	}

	const elf64_program_header_t *programs =
		(const elf64_program_header_t *)(image_data + header->phoff);
	uint64_t min_vaddr = UINT64_MAX;
	uint64_t max_vaddr = 0;
	for (uint16_t i = 0; i < header->phnum; i++) {
		const elf64_program_header_t *program =
			(const elf64_program_header_t *)((const uint8_t *)programs +
											 (uint64_t)i *
												 header->phentsize);
		if (program->type == MODULE_ELF_PROGRAM_INTERP ||
			program->type == MODULE_ELF_PROGRAM_TLS) {
			*error_out = "unsupported ELF interpreter or TLS segment";
			return false;
		}
		if (program->type != ELF_PROGRAM_LOAD)
			continue;
		if (program->filesz > program->memsz ||
			(program->filesz != 0 &&
			 (!module_range_valid(program->offset, program->filesz) ||
			  program->offset + program->filesz > image_size)) ||
			(program->memsz != 0 &&
			 !module_range_valid(program->vaddr, program->memsz)) ||
			(program->align > 1 &&
			 ((program->align & (program->align - 1)) != 0 ||
			  program->vaddr % program->align !=
				  program->offset % program->align))) {
			*error_out = "invalid load segment";
			return false;
		}
		if (program->memsz == 0)
			continue;
		if (program->vaddr + program->memsz >
			UINT64_MAX - (PAGE_SIZE - 1)) {
			*error_out = "load segment address overflow";
			return false;
		}
		uint64_t start = ALIGN_DOWN(program->vaddr, PAGE_SIZE);
		uint64_t end = ALIGN_UP(program->vaddr + program->memsz, PAGE_SIZE);
		if (start < min_vaddr)
			min_vaddr = start;
		if (end > max_vaddr)
			max_vaddr = end;
	}
	if (min_vaddr == UINT64_MAX || max_vaddr <= min_vaddr ||
		max_vaddr - min_vaddr > SIZE_MAX ||
		max_vaddr - min_vaddr > MODULE_MAX_IMAGE_SIZE) {
		*error_out = "module has no valid loadable segments";
		return false;
	}

	size_t mapped_size = (size_t)(max_vaddr - min_vaddr);
	size_t page_count = mapped_size / PAGE_SIZE;
	uintptr_t base = (uintptr_t)valloc(kvctx, page_count, VALLOC_RWX);
	if (!base) {
		*error_out = "failed to allocate module memory";
		return false;
	}
	memset((void *)base, 0, mapped_size);

	uint8_t *page_flags = (uint8_t *)kmalloc(page_count);
	if (!page_flags) {
		vfree(kvctx, (void *)base);
		*error_out = "failed to allocate module page map";
		return false;
	}
	memset(page_flags, 0, page_count);

	bool load_ok = true;
	for (uint16_t i = 0; i < header->phnum; i++) {
		const elf64_program_header_t *program =
			(const elf64_program_header_t *)((const uint8_t *)programs +
											 (uint64_t)i *
												 header->phentsize);
		if (program->type != ELF_PROGRAM_LOAD || program->memsz == 0)
			continue;

		uintptr_t segment_address;
		if (!module_image_address(base, min_vaddr, mapped_size,
								  program->vaddr, program->memsz,
								  &segment_address)) {
			*error_out = "load segment outside module image";
			load_ok = false;
			break;
		}
		if (program->filesz)
			memcpy((void *)segment_address, image_data + program->offset,
				   program->filesz);

		uint64_t first_page =
			(ALIGN_DOWN(program->vaddr, PAGE_SIZE) - min_vaddr) / PAGE_SIZE;
		uint64_t end_page =
			(ALIGN_UP(program->vaddr + program->memsz, PAGE_SIZE) -
			 min_vaddr) /
			PAGE_SIZE;
		for (uint64_t page = first_page; page < end_page; page++)
			page_flags[page] |=
				(uint8_t)(program->flags &
						  (MODULE_ELF_PF_WRITE | MODULE_ELF_PF_EXEC));
	}

	struct module_elf64_section_header imports_section;
	struct module_elf64_section_header module_section;
	bool has_imports_section =
		load_ok && module_find_section(image_data, image_size, header,
									   ".axapi.imports", &imports_section);
	if (load_ok &&
		!module_find_section(image_data, image_size, header, ".aurix.mod",
							 &module_section)) {
		*error_out = "module metadata section is missing";
		load_ok = false;
	}

	if (load_ok)
		load_ok = module_apply_relocations(base, min_vaddr, mapped_size,
										  programs, header->phnum,
										  error_out);
	if (load_ok && has_imports_section)
		load_ok = module_resolve_imports(
			base, min_vaddr, mapped_size, programs, header->phnum,
			&imports_section, error_out, missing_symbol_out,
			missing_symbol_capacity);

	struct axmod_info *module_info = NULL;
	if (load_ok) {
		uintptr_t module_info_address;
		if (module_section.type != MODULE_ELF_SECTION_PROGBITS ||
			!(module_section.flags & MODULE_ELF_SECTION_ALLOC) ||
			module_section.size != sizeof(struct axmod_info) ||
			!module_image_address(base, min_vaddr, mapped_size,
								  module_section.addr, module_section.size,
								  &module_info_address) ||
			!module_range_has_flags(programs, header->phnum, base,
									min_vaddr, module_info_address,
									sizeof(struct axmod_info), 0)) {
			*error_out = "invalid module metadata section";
			load_ok = false;
		} else {
			module_info = (struct axmod_info *)module_info_address;
			if ((module_info->name &&
				 !module_string_valid(programs, header->phnum, base,
									  min_vaddr, mapped_size,
									  module_info->name)) ||
				(module_info->desc &&
				 !module_string_valid(programs, header->phnum, base,
									  min_vaddr, mapped_size,
									  module_info->desc)) ||
				(module_info->author &&
				 !module_string_valid(programs, header->phnum, base,
									  min_vaddr, mapped_size,
									  module_info->author)) ||
				(module_info->mod_init &&
				 !module_range_has_flags(programs, header->phnum, base,
										 min_vaddr,
										 (uintptr_t)module_info->mod_init, 1,
										 MODULE_ELF_PF_EXEC)) ||
				(module_info->mod_exit &&
				 !module_range_has_flags(programs, header->phnum, base,
										 min_vaddr,
										 (uintptr_t)module_info->mod_exit, 1,
										 MODULE_ELF_PF_EXEC))) {
				*error_out = "invalid module metadata pointers";
				load_ok = false;
			}
		}
	}

	for (size_t i = 0; load_ok && i < page_count; i++) {
		if ((page_flags[i] & (MODULE_ELF_PF_WRITE | MODULE_ELF_PF_EXEC)) ==
			(MODULE_ELF_PF_WRITE | MODULE_ELF_PF_EXEC)) {
			*error_out = "module requests writable executable memory";
			load_ok = false;
		}
	}
	if (load_ok &&
		!module_apply_page_permissions(base, page_flags, page_count)) {
		*error_out = "failed to set module page permissions";
		load_ok = false;
	}

	kfree(page_flags);
	if (!load_ok) {
		vfree(kvctx, (void *)base);
		return false;
	}

	*module_info_out = module_info;
	*module_base_out = base;
	return true;
}

