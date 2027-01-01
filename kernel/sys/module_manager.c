/*********************************************************************************/
/* Module Name:  module_manager.c */
/* Project:      AurixOS */
/*                                                                               */
/* Copyright (c) 2024-2026 Jozef Nagy */
/*                                                                               */
/* This source is subject to the MIT License. */
/* See License.txt in the root of this repository. */
/* All other rights reserved. */
/*********************************************************************************/

#include <aurix.h>
#include <aurix/sys/aurix/mod.h>
#include <boot/axprot.h>
#include <lib/string.h>
#include <mm/heap.h>
#include <sys/module.h>
#include <sys/process.h>
#include <sys/scheduler.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct managed_module {
	char filename[33];
	module_state_t state;
	int init_result;
	struct axmod_info *info;
	uintptr_t image_base;
	struct managed_module *next;
};

static spinlock_t module_manager_lock;
static struct managed_module *module_records;
static bool module_manager_initialized;

static struct managed_module *module_record_create(
	const struct aurix_module *boot_module)
{
	struct managed_module *record =
		(struct managed_module *)kmalloc(sizeof(*record));
	if (!record)
		return NULL;

	memset(record, 0, sizeof(*record));
	memcpy(record->filename, boot_module->filename,
		   sizeof(boot_module->filename));
	record->filename[sizeof(boot_module->filename)] = '\0';
	record->state = MODULE_STATE_PENDING;

	spinlock_acquire(&module_manager_lock);
	record->next = module_records;
	module_records = record;
	spinlock_release(&module_manager_lock);
	return record;
}

static void module_record_set_state(struct managed_module *record,
								   module_state_t state, int init_result)
{
	spinlock_acquire(&module_manager_lock);
	record->state = state;
	record->init_result = init_result;
	spinlock_release(&module_manager_lock);
}

static const char *module_record_name(const struct managed_module *record)
{
	if (record->info && record->info->name && record->info->name[0])
		return record->info->name;
	return record->filename;
}

static uint64_t module_init_thread(uintptr_t argument)
{
	struct managed_module *record = (struct managed_module *)argument;
	if (!record) {
		error("module manager: init thread has no module record\n");
		return 0;
	}
	if (!record->info || !record->info->mod_init) {
		module_record_set_state(record, MODULE_STATE_FAILED, 0);
		error("module %s: init thread has no mod_init callback\n",
			  record->filename);
		return 0;
	}

	module_record_set_state(record, MODULE_STATE_LOADING, 0);
	int result = record->info->mod_init();
	if (result != 0) {
		module_record_set_state(record, MODULE_STATE_FAILED, result);
		error("module %s: mod_init returned %d\n",
			  module_record_name(record), result);
	} else {
		module_record_set_state(record, MODULE_STATE_LOADED, 0);
		success("module %s loaded\n", module_record_name(record));
	}
	return (uint64_t)(int64_t)result;
}

void module_manager_init(void)
{
	if (module_manager_initialized) {
		warn("module manager is already initialized\n");
		return;
	}

	spinlock_init(&module_manager_lock);
	module_records = NULL;
	module_manager_initialized = true;
}

bool module_manager_get_state(const char *module_filename,
							  module_state_t *state_out,
							  int *init_result_out)
{
	if (!module_manager_initialized || !module_filename || !state_out)
		return false;

	bool found = false;
	spinlock_acquire(&module_manager_lock);
	for (struct managed_module *record = module_records; record;
		 record = record->next) {
		if (!streq(record->filename, module_filename))
			continue;
		*state_out = record->state;
		if (init_result_out)
			*init_result_out = record->init_result;
		found = true;
		break;
	}
	spinlock_release(&module_manager_lock);
	return found;
}

void module_manager_load_boot_modules(void)
{
	if (!module_manager_initialized) {
		error("module manager has not been initialized\n");
		return;
	}
	if (!boot_params || !boot_params->module_count)
		return;
	if (!boot_params->modules) {
		error("module manager: boot protocol has modules but no module list\n");
		return;
	}

	for (uint32_t i = 0; i < boot_params->module_count; i++) {
		const struct aurix_module *boot_module = &boot_params->modules[i];
		char filename[sizeof(boot_module->filename) + 1];
		memcpy(filename, boot_module->filename, sizeof(boot_module->filename));
		filename[sizeof(boot_module->filename)] = '\0';
		struct managed_module *record = module_record_create(boot_module);
		if (!record) {
			error("module %s: no memory for manager record\n", filename);
			continue;
		}

#if !defined(__x86_64__)
		module_record_set_state(record, MODULE_STATE_FAILED, 0);
		error("module %s: ELF loading is unsupported on this architecture\n",
			  record->filename);
		continue;
#else
		if (!scheduler_ready()) {
			module_record_set_state(record, MODULE_STATE_FAILED, 0);
			error("module %s: scheduler is not ready\n", record->filename);
			continue;
		}

		char missing_symbol[128] = { 0 };
		const char *load_error = NULL;
		struct axmod_info *info = NULL;
		uintptr_t module_base = 0;
		if (!module_loader_load_image(
				boot_module->addr, boot_module->size, &info, &module_base,
				&load_error, missing_symbol, sizeof(missing_symbol))) {
			module_record_set_state(record, MODULE_STATE_FAILED, 0);
			if (missing_symbol[0]) {
				error("module %s: unresolved kernel import '%s'\n",
					  record->filename, missing_symbol);
			} else {
				error("module %s: %s\n", record->filename,
					  load_error ? load_error : "load failed");
			}
			continue;
		}

		record->info = info;
		record->image_base = module_base;
		if (!info->mod_init) {
			module_record_set_state(record, MODULE_STATE_FAILED, 0);
			error("module %s: missing mod_init callback\n",
				  record->filename);
			record->info = NULL;
			record->image_base = 0;
			vfree(kvctx, (void *)module_base);
			continue;
		}

		struct process *process = process_create_kernel_thread(
			process_manager_init_process(), module_record_name(record),
			(uintptr_t)module_init_thread, (uintptr_t)record);
		if (!process || !process->main_thread) {
			module_record_set_state(record, MODULE_STATE_FAILED, 0);
			error("module %s: failed to create init thread\n",
				  record->filename);
			record->info = NULL;
			record->image_base = 0;
			vfree(kvctx, (void *)module_base);
			continue;
		}
		if (!scheduler_thread_add(process->main_thread)) {
			module_record_set_state(record, MODULE_STATE_FAILED, 0);
			error("module %s: failed to schedule init thread\n",
				  record->filename);
		}
#endif
	}
}
