/*********************************************************************************/
/* Module Name:  config.h */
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
/* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 */
/* AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER */
/* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 */
/* OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 */
/* SOFTWARE. */
/*********************************************************************************/

#ifndef _CONFIG_CONFIG_H
#define _CONFIG_CONFIG_H

#include <stdint.h>

#define MAX_BOOT_ENTRIES 16
#define MAX_BOOT_MODULES 16

enum {
	UI_TEXT = 0,
	UI_MODERN = 1
};

struct axboot_entry {
	char *name;
	char *description;
	char *image_path;
	int protocol;
};

struct axboot_cfg {
	int default_entry;
	int timeout;
	int ui_mode;

	int entry_count;
	struct axboot_entry entries[MAX_BOOT_ENTRIES];

	char *bootlog_filename;
	char *modules[MAX_BOOT_MODULES];
};

void config_init(void);

int config_get_timeout();
int config_get_default();
int config_get_entry_count();
struct axboot_entry *config_get_entries();
int config_get_ui_mode();
char **config_get_modules(uint32_t *count);

#endif /* _CONFIG_CONFIG_H */
