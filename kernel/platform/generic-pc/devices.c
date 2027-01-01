/*********************************************************************************/
/* Module Name:  devices.c */
/* Project:      AurixOS */
/*                                                                               */
/* Copyright (c) 2024-2026 Jozef Nagy */
/*                                                                               */
/* This source is subject to the MIT License. */
/* See License.txt in the root of this repository. */
/* All other rights reserved. */
/*********************************************************************************/

#include <arch/cpu/cpu.h>
#include <aurix/axapi.h>
#include <aurix/hardware.h>
#include <debug/log.h>
#include <platform/devices.h>

#include <stdint.h>

#define I8042_DATA_PORT 0x60
#define I8042_STATUS_PORT 0x64
#define I8042_IRQ 1

static struct aurix_i8042_platform_data i8042_platform_data = {
	.data_port = I8042_DATA_PORT,
	.status_port = I8042_STATUS_PORT,
	.irq = I8042_IRQ,
};

static struct device i8042_device = {
	.name = "i8042",
	.bus_type = AURIX_DEVICE_BUS_PLATFORM,
	.bus_data = &i8042_platform_data,
};

void platform_devices_init(void)
{
	if (inb(I8042_STATUS_PORT) == UINT8_MAX) {
		debug("i8042 controller not present\n");
		return;
	}

	if (device_register(&i8042_device) != 0)
		error("failed to register i8042 platform device\n");
}
