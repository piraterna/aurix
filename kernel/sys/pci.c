/*********************************************************************************/
/* Module Name:  pci.c */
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
#include <boot/axprot.h>
#include <lib/string.h>
#include <mm/heap.h>
#include <sys/device.h>
#include <sys/pci.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCI_CONFIG_ADDRESS 0xCF8
#define PCI_CONFIG_DATA 0xCFC
#define PCI_CONFIG_SPACE_SIZE 256

struct pci_device_record {
	struct device device;
	struct aurix_pci_device_info info;
	char name[32];
};

static spinlock_t pci_config_lock;
static bool pci_initialized;

static int pci_validate_access(uint8_t device, uint8_t function,
							   uint16_t offset, uint8_t width)
{
	if (device >= 32 || function >= 8 || offset >= PCI_CONFIG_SPACE_SIZE ||
		(width != 1 && width != 2 && width != 4) ||
		offset % width != 0 || width > PCI_CONFIG_SPACE_SIZE - offset)
		return -1;
	return 0;
}

int ax_pci_config_read(uint8_t bus, uint8_t device, uint8_t function,
					   uint16_t offset, uint8_t width,
					   uint32_t *value_out)
{
	if (!pci_initialized || !value_out ||
		pci_validate_access(device, function, offset, width) != 0)
		return -1;

#if defined(__x86_64__)
	spinlock_acquire(&pci_config_lock);
	uint32_t address = 0x80000000U | ((uint32_t)bus << 16) |
					   ((uint32_t)device << 11) |
					   ((uint32_t)function << 8) | (offset & 0xFC);
	ax_outdw(PCI_CONFIG_ADDRESS, address);
	uint32_t value = ax_indw(PCI_CONFIG_DATA);
	spinlock_release(&pci_config_lock);
	*value_out = (value >> ((offset & 3) * 8)) &
				 (width == 1 ? 0xFFU : width == 2 ? 0xFFFFU : UINT32_MAX);
	return 0;
#else
	(void)bus;
	return -1;
#endif
}

int ax_pci_config_write(uint8_t bus, uint8_t device, uint8_t function,
						uint16_t offset, uint8_t width, uint32_t value)
{
	if (!pci_initialized ||
		pci_validate_access(device, function, offset, width) != 0)
		return -1;

#if defined(__x86_64__)
	spinlock_acquire(&pci_config_lock);
	uint32_t address = 0x80000000U | ((uint32_t)bus << 16) |
					   ((uint32_t)device << 11) |
					   ((uint32_t)function << 8) | (offset & 0xFC);
	ax_outdw(PCI_CONFIG_ADDRESS, address);
	uint16_t port = PCI_CONFIG_DATA + (offset & 3);
	if (width == 1)
		ax_outb(port, (uint8_t)value);
	else if (width == 2)
		ax_outw(port, (uint16_t)value);
	else
		ax_outdw(port, value);
	spinlock_release(&pci_config_lock);
	return 0;
#else
	(void)bus;
	(void)value;
	return -1;
#endif
}

int ax_pci_enumerate(aurix_pci_enumerate_callback callback, void *context)
{
	if (!pci_initialized || !callback)
		return -1;

#if defined(__x86_64__)
	int count = 0;
	for (uint16_t bus = 0; bus < 256; bus++) {
		for (uint8_t device = 0; device < 32; device++) {
			uint32_t id;
			if (ax_pci_config_read((uint8_t)bus, device, 0, 0, 4, &id) != 0)
				return -1;
			if ((uint16_t)id == 0xFFFF || (uint16_t)id == 0)
				continue;

			uint32_t header;
			if (ax_pci_config_read((uint8_t)bus, device, 0, 0x0E, 1,
								   &header) != 0)
				return -1;
			uint8_t function_count = (header & 0x80) ? 8 : 1;
			for (uint8_t function = 0; function < function_count; function++) {
				if (function != 0 &&
					ax_pci_config_read((uint8_t)bus, device, function, 0, 4,
									   &id) != 0)
					return -1;
				if ((uint16_t)id == 0xFFFF || (uint16_t)id == 0)
					continue;

				struct aurix_pci_device_info info = { 0 };
				info.bus = (uint8_t)bus;
				info.device = device;
				info.function = function;
				info.vendor_id = (uint16_t)id;
				info.device_id = (uint16_t)(id >> 16);

				uint32_t value;
				if (ax_pci_config_read(info.bus, device, function, 8, 1,
									   &value) != 0)
					return -1;
				info.revision = (uint8_t)value;
				if (ax_pci_config_read(info.bus, device, function, 9, 1,
									   &value) != 0)
					return -1;
				info.prog_if = (uint8_t)value;
				if (ax_pci_config_read(info.bus, device, function, 10, 1,
									   &value) != 0)
					return -1;
				info.subclass = (uint8_t)value;
				if (ax_pci_config_read(info.bus, device, function, 11, 1,
									   &value) != 0)
					return -1;
				info.class_code = (uint8_t)value;
				if (ax_pci_config_read(info.bus, device, function, 0x0E, 1,
									   &value) != 0)
					return -1;
				info.header_type = (uint8_t)value;

				uint8_t bar_count =
					(info.header_type & 0x7F) == 0 ? 6 :
					(info.header_type & 0x7F) == 1 ? 2 :
														 0;
				for (uint8_t bar = 0; bar < bar_count; bar++) {
					if (ax_pci_config_read(info.bus, device, function,
										   (uint16_t)(0x10 + bar * 4), 4,
										   &value) != 0)
						return -1;
					info.bars[bar] = value;
				}

				if (ax_pci_config_read(info.bus, device, function, 0x3C, 1,
									   &value) != 0)
					return -1;
				info.interrupt_line = (uint8_t)value;
				if (ax_pci_config_read(info.bus, device, function, 0x3D, 1,
									   &value) != 0)
					return -1;
				info.interrupt_pin = (uint8_t)value;

				count++;
				if (!callback(&info, context))
					return count;
			}
		}
	}
	return count;
#else
	(void)context;
	return -1;
#endif
}

struct pci_registration_state {
	bool failed;
};

static bool pci_register_device(const struct aurix_pci_device_info *info,
								void *context)
{
	struct pci_registration_state *state =
		(struct pci_registration_state *)context;
	struct pci_device_record *record =
		(struct pci_device_record *)kmalloc(sizeof(*record));
	if (!record) {
		error("pci: unable to allocate a device record\n");
		state->failed = true;
		return false;
	}
	memset(record, 0, sizeof(*record));
	record->info = *info;
	snprintf(record->name, sizeof(record->name), "pci-%x:%x.%x",
			 info->bus, info->device, info->function);
	record->device.name = record->name;
	record->device.bus_type = AURIX_DEVICE_BUS_PCI;
	record->device.bus_data = &record->info;
	if (device_register(&record->device) != 0) {
		error("pci: failed to register %s\n", record->name);
		kfree(record);
		state->failed = true;
		return false;
	}
	return true;
}

int pci_init(void)
{
#if defined(__x86_64__)
	spinlock_init(&pci_config_lock);
	pci_initialized = true;
	struct pci_registration_state state = { 0 };
	int count = ax_pci_enumerate(pci_register_device, &state);
	if (count < 0 || state.failed) {
		error("pci: enumeration failed\n");
		return -1;
	}
	success("pci: registered %d devices\n", count);
	return count;
#else
	warn("pci: configuration access is unsupported on this architecture\n");
	return -1;
#endif
}
