/*********************************************************************************/
/* Module Name:  config.c */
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

#include <axboot.h>
#include <config/config.h>
#include <lib/string.h>
#include <loader/loader.h>
#include <mm/mman.h>
#include <print.h>
#include <time/dt.h>
#include <vfs/vfs.h>

#include <stddef.h>
#include <stdint.h>

#define DEFAULT_ENTRY 0
// default timeout of 0 disables the UI entirely, which is essentialy what
// *should* happen now since the UI is... in a catastrophic state. Just remember
// to set this back to 30 once the UI is ready
#define DEFAULT_TIMEOUT 1
// #define DEFAULT_TIMEOUT 30

char *config_paths[] = {
	"\\AxBoot\\axboot.cfg",
	"\\axboot.cfg",
	"\\EFI\\axboot.cfg",
	"\\EFI\\BOOT\\axboot.cfg",
};

struct axboot_cfg failover_cfg = {
	.default_entry = DEFAULT_ENTRY,
	.timeout = DEFAULT_TIMEOUT,
	.ui_mode = UI_TEXT,

	//.entry_count = 0,
	.entry_count = 1,
	.bootlog_filename = NULL,
	.entries[0] = {
		.name = "AurixOS",
		.description = "Boot the Aurix Operating System",
		.image_path = "\\System\\axkrnl",
		.protocol = PROTO_AURIX
	},
	.modules = {
		"\\System\\support\\serial16550.sys",
		"\\System\\support\\i8042_ps2.sys",
		"\\System\\support\\pci.sys"
	}
};

struct axboot_cfg *cfg = NULL;

static char *config_trim(char *value)
{
	while (*value == ' ' || *value == '\t')
		value++;

	char *end = value + strlen(value);
	while (end > value &&
		   (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r'))
		end--;
	*end = '\0';

	return value;
}

static int config_parse_int(char *value)
{
	int result = 0;
	int sign = 1;

	value = config_trim(value);
	if (*value == '-') {
		sign = -1;
		value++;
	} else if (*value == '+') {
		value++;
	}

	while (*value >= '0' && *value <= '9') {
		result = result * 10 + (*value - '0');
		value++;
	}

	return sign * result;
}

static void config_parse(char *config_buf, size_t config_len)
{
	struct axboot_entry *entry = NULL;
	size_t line_start = 0;

	memset(cfg->entries, 0, sizeof(cfg->entries));
	cfg->entry_count = 0;

	while (line_start <= config_len) {
		size_t line_end = line_start;
		while (line_end < config_len && config_buf[line_end] != '\n')
			line_end++;

		if (line_end < config_len)
			config_buf[line_end] = '\0';
		else
			config_buf[config_len] = '\0';

		char *line = config_trim(&config_buf[line_start]);

		if (*line == '\0' || *line == ';' || *line == '#') {
			line_start = line_end + 1;
			continue;
		}

		if (*line == '[') {
			char *section = line + 1;
			char *close = strchr(section, ']');
			if (close)
				*close = '\0';
			section = config_trim(section);

			entry = NULL;
			if (strcmp(section, "General") == 0) {
				entry = NULL;
			} else if (cfg->entry_count < MAX_BOOT_ENTRIES) {
				entry = &(cfg->entries[cfg->entry_count]);
				memset(entry, 0, sizeof(*entry));
				entry->name = section;
				entry->protocol = PROTO_UNSUPPORTED;
				cfg->entry_count++;
			}
		} else {
			char *equals = strchr(line, '=');
			if (equals) {
				*equals = '\0';
				char *key = config_trim(line);
				char *value = config_trim(equals + 1);

				char *comment = strchr(value, ';');
				if (comment)
					*comment = '\0';
				comment = strchr(value, '#');
				if (comment)
					*comment = '\0';
				value = config_trim(value);

				if (entry == NULL) {
					if (strcmp(key, "default_entry") == 0 ||
						strcmp(key, "default") == 0)
						cfg->default_entry =
							config_parse_int(value);
					else if (strcmp(key, "timeout") == 0)
						cfg->timeout = config_parse_int(value);
					else if (strcmp(key, "ui_mode") == 0 ||
							 strcmp(key, "ui") == 0) {
						if (strcmp(value, "modern") == 0 ||
							strcmp(value, "1") == 0)
							cfg->ui_mode = UI_MODERN;
						else
							cfg->ui_mode = UI_TEXT;
					}
				} else {
					if (strcmp(key, "name") == 0)
						entry->name = value;
					else if (strcmp(key, "description") == 0)
						entry->description = value;
					else if (strcmp(key, "image_path") == 0 ||
							 strcmp(key, "image") == 0)
						entry->image_path = value;
					else if (strcmp(key, "protocol") == 0)
						entry->protocol = proto_str_to_int(value);
				}
			}
		}

		if (line_end == config_len)
			break;
		line_start = line_end + 1;
	}

	/* Rebuild the entry list so incomplete sections are ignored. */
	int valid_count = 0;
	for (int i = 0; i < MAX_BOOT_ENTRIES; i++) {
		if (cfg->entries[i].name && *cfg->entries[i].name &&
			cfg->entries[i].image_path && *cfg->entries[i].image_path) {
			if (valid_count != i)
				cfg->entries[valid_count] = cfg->entries[i];
			valid_count++;
		}
	}

	cfg->entry_count = valid_count;
}

void config_init(void)
{
	if (cfg) {
		debug("Config has already been parsed!\n");
		return;
	}

	cfg = (struct axboot_cfg *)mem_alloc(sizeof(struct axboot_cfg));
	if (!cfg) {
		debug("Failed to allocate memory for config! Using default config...");
		cfg = &failover_cfg;
		return;
	}
	memcpy(cfg, &failover_cfg, sizeof(*cfg));

	// create a filename for boot log
	// format: \AXBOOT_LOG-YY-MM-DD_HHMMSS.txt
	char bootlog_fn[33];
	struct datetime dt;
	get_datetime(&dt);

	snprintf(bootlog_fn, 33, "\\AXBOOT_LOG-%u-%u-%u_%u%u%u.txt", dt.year,
			 dt.month, dt.day, dt.h, dt.m, dt.s);
	cfg->bootlog_filename = (char *)mem_alloc(ARRAY_LENGTH(bootlog_fn));
	if (!cfg->bootlog_filename) {
		debug("Error!\n");
	} else {
		strncpy(cfg->bootlog_filename, (char *)&bootlog_fn, 33);
	}

	char *config_buf = NULL;
	size_t config_len = 0;
	uint8_t open = 0;

	for (size_t i = 0; i < ARRAY_LENGTH(config_paths); i++) {
		vfs_read(config_paths[i], &config_buf, &config_len);
		if (config_buf != NULL) {
			open = 1;
			break;
		}
	}

	if (open == 0) {
		debug(
			"config_init(): Couldn't open a configuration file! Entering console...\n");
		// console();
		while (1)
			;
	}

	config_parse(config_buf, config_len);
}

int config_get_timeout()
{
	return (cfg ? cfg->timeout : 0);
}

int config_get_default()
{
	return (cfg ? cfg->default_entry : 0);
}

int config_get_entry_count()
{
	return (cfg ? cfg->entry_count : 0);
}

struct axboot_entry *config_get_entries()
{
	return &(cfg->entries[0]);
}

int config_get_ui_mode()
{
	return (cfg ? cfg->ui_mode : 0);
}

char **config_get_modules(uint32_t *count)
{
	if (count) {
		*count = 0;
		while (cfg->modules[*count]) {
			*count += 1;
		}
	}

	return cfg->modules;
}
