/*********************************************************************************/
/* Module Name:  module.h */
/* Project:      AurixOS */
/*                                                                               */
/* Copyright (c) 2024-2026 Jozef Nagy */
/*                                                                               */
/* This source is subject to the MIT License. */
/* See License.txt in the root of this repository. */
/* All other rights reserved. */
/*********************************************************************************/

#ifndef _SYS_MODULE_H
#define _SYS_MODULE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct axmod_info;

typedef enum module_state {
	MODULE_STATE_PENDING,
	MODULE_STATE_LOADING,
	MODULE_STATE_LOADED,
	MODULE_STATE_FAILED
} module_state_t;

void module_manager_init(void);
void module_manager_load_boot_modules(void);
bool module_manager_get_state(const char *module_filename,
							  module_state_t *state_out,
							  int *init_result_out);

bool module_loader_load_image(const void *image, size_t image_size,
							  struct axmod_info **module_info_out,
							  uintptr_t *module_base_out,
							  const char **error_out,
							  char *missing_symbol_out,
							  size_t missing_symbol_capacity);

#endif
