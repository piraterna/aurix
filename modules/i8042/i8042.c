/*********************************************************************************/
/* Module Name:  i8042.c */
/* Project:      AurixOS */
/*                                                                               */
/* Copyright (c) 2024-2026 Jozef Nagy */
/*                                                                               */
/* This source is subject to the MIT License. */
/* See License.txt in the root of this repository. */
/* All other rights reserved. */
/*********************************************************************************/

#include <aurix/axapi.h>
#include <aurix/sys/aurix/mod.h>

#include <stdbool.h>
#include <stdint.h>

#if defined(__x86_64__)
#define I8042_STATUS_OUTPUT_FULL (1U << 0)
#define I8042_STATUS_INPUT_FULL (1U << 1)
#define I8042_STATUS_AUXILIARY (1U << 5)
#define I8042_COMMAND_READ_CONFIG 0x20
#define I8042_COMMAND_WRITE_CONFIG 0x60
#define I8042_COMMAND_ENABLE_KEYBOARD 0xAE
#define I8042_COMMAND_DISABLE_KEYBOARD 0xAD
#define I8042_TIMEOUT_SPINS 100000U
#define I8042_SCANCODE_QUEUE_SIZE 64U
#define I8042_SCANCODE_QUEUE_MASK (I8042_SCANCODE_QUEUE_SIZE - 1U)

struct i8042_controller_state {
	uint16_t data_port;
	uint16_t status_port;
	uint8_t irq;
	uint8_t scancodes[I8042_SCANCODE_QUEUE_SIZE];
	uint32_t scancode_head;
	uint32_t scancode_tail;
	uint32_t dropped_scancodes;
};

static struct i8042_controller_state controller_state;
static struct device *bound_device;

static void i8042_queue_scancode(struct i8042_controller_state *state,
								 uint8_t scancode)
{
	uint32_t head =
		__atomic_load_n(&state->scancode_head, __ATOMIC_RELAXED);
	uint32_t tail =
		__atomic_load_n(&state->scancode_tail, __ATOMIC_ACQUIRE);
	if (head - tail >= I8042_SCANCODE_QUEUE_SIZE) {
		__atomic_add_fetch(&state->dropped_scancodes, 1,
						   __ATOMIC_RELAXED);
		return;
	}

	state->scancodes[head & I8042_SCANCODE_QUEUE_MASK] = scancode;
	__atomic_store_n(&state->scancode_head, head + 1, __ATOMIC_RELEASE);
}

static bool i8042_dequeue_scancode(struct i8042_controller_state *state,
								   uint8_t *scancode)
{
	uint32_t tail =
		__atomic_load_n(&state->scancode_tail, __ATOMIC_RELAXED);
	uint32_t head =
		__atomic_load_n(&state->scancode_head, __ATOMIC_ACQUIRE);
	if (tail == head)
		return false;

	*scancode = state->scancodes[tail & I8042_SCANCODE_QUEUE_MASK];
	__atomic_store_n(&state->scancode_tail, tail + 1, __ATOMIC_RELEASE);
	return true;
}

static void i8042_test_loop(void)
{
	uint32_t reported_drops = 0;
	for (;;) {
		uint8_t scancode;
		if (i8042_dequeue_scancode(&controller_state, &scancode)) {
			mod_log("scancode: 0x%02x\n", scancode);
			continue;
		}

		uint32_t dropped = __atomic_load_n(
			&controller_state.dropped_scancodes, __ATOMIC_ACQUIRE);
		if (dropped != reported_drops) {
			mod_log("dropped %u scancode(s)\n",
					dropped - reported_drops);
			reported_drops = dropped;
		}
		sleep_ms(10);
	}
}

static bool i8042_wait_input_empty(uint16_t status_port)
{
	for (uint32_t spin = 0; spin < I8042_TIMEOUT_SPINS; spin++) {
		if (!(ax_inb(status_port) & I8042_STATUS_INPUT_FULL))
			return true;
	}
	return false;
}

static bool i8042_send_command(struct i8042_controller_state *state,
							   uint8_t command)
{
	if (!i8042_wait_input_empty(state->status_port))
		return false;
	ax_outb(state->status_port, command);
	return true;
}

static bool i8042_read_config(struct i8042_controller_state *state,
							  uint8_t *config)
{
	if (!config ||
		!i8042_send_command(state, I8042_COMMAND_READ_CONFIG))
		return false;

	for (uint32_t spin = 0; spin < I8042_TIMEOUT_SPINS; spin++) {
		if (ax_inb(state->status_port) & I8042_STATUS_OUTPUT_FULL) {
			*config = ax_inb(state->data_port);
			return true;
		}
	}
	return false;
}

static bool i8042_write_config(struct i8042_controller_state *state,
							   uint8_t config)
{
	if (!i8042_send_command(state, I8042_COMMAND_WRITE_CONFIG) ||
		!i8042_wait_input_empty(state->status_port))
		return false;

	ax_outb(state->data_port, config);
	return i8042_wait_input_empty(state->status_port);
}

static bool i8042_matches(const struct device *device)
{
	return device && device->bus_type == AURIX_DEVICE_BUS_PLATFORM &&
		   streq(device->name, "i8042");
}

static void i8042_irq(void *context)
{
	struct i8042_controller_state *state =
		(struct i8042_controller_state *)context;
	if (!state)
		return;

	uint8_t status = ax_inb(state->status_port);
	if (!(status & I8042_STATUS_OUTPUT_FULL) ||
		(status & I8042_STATUS_AUXILIARY))
		return;

	uint8_t scancode = ax_inb(state->data_port);
	i8042_queue_scancode(state, scancode);
}

static int i8042_probe(struct device *device)
{
	if (!device || device->bus_type != AURIX_DEVICE_BUS_PLATFORM ||
		!device->bus_data) {
		return -1;
	}

	struct aurix_i8042_platform_data *platform_data =
		(struct aurix_i8042_platform_data *)device->bus_data;
	if (platform_data->irq >= 16 || platform_data->data_port == 0 ||
		platform_data->status_port == 0) {
		mod_log("controller not present\n");
		return -1;
	}

	controller_state.data_port = platform_data->data_port;
	controller_state.status_port = platform_data->status_port;
	controller_state.irq = platform_data->irq;
	if (ax_inb(controller_state.status_port) == UINT8_MAX) {
		mod_log("controller not responding\n");
		return -1;
	}

	uint8_t old_config;
	if (!i8042_read_config(&controller_state, &old_config)) {
		mod_log("unable to read controller configuration\n");
		return -1;
	}

	if (ax_irq_register(controller_state.irq, i8042_irq,
						&controller_state) != 0) {
		mod_log("unable to register keyboard IRQ\n");
		return -1;
	}

	uint8_t config = (uint8_t)((old_config | 1U) & ~(1U << 4));
	if (!i8042_write_config(&controller_state, config) ||
		!i8042_send_command(&controller_state,
							I8042_COMMAND_ENABLE_KEYBOARD)) {
		(void)i8042_write_config(&controller_state, old_config);
		if (ax_irq_unregister(controller_state.irq, i8042_irq,
							  &controller_state) != 0)
			mod_log("unable to roll back keyboard IRQ registration\n");
		mod_log("unable to enable keyboard port\n");
		return -1;
	}

	device->driver_data = &controller_state;
	bound_device = device;
	mod_log("controller detected; keyboard IRQ registered\n");
	return 0;
}

static void i8042_remove(struct device *device)
{
	if (!device || device->driver_data != &controller_state)
		return;

	if (ax_irq_unregister(controller_state.irq, i8042_irq,
						  device->driver_data) != 0) {
		mod_log("unable to unregister keyboard IRQ\n");
		return;
	}

	uint8_t config;
	if (i8042_read_config(&controller_state, &config)) {
		config &= (uint8_t)~1U;
		(void)i8042_write_config(&controller_state, config);
	}
	(void)i8042_send_command(&controller_state,
							 I8042_COMMAND_DISABLE_KEYBOARD);
	device->driver_data = NULL;
	bound_device = NULL;
}

static struct driver i8042_driver = {
	.name = "i8042_ps2",
	.match = i8042_matches,
	.probe = i8042_probe,
	.remove = i8042_remove,
};
#endif

static int i8042_init(void)
{
	mod_log("initializing i8042 PS/2 driver\n");
#if !defined(__x86_64__)
	mod_log("unsupported architecture\n");
	return -1;
#else
	if (driver_register(&i8042_driver) != 0) {
		mod_log("failed to register driver\n");
		return -1;
	}
	if (bound_device && bound_device->driver == &i8042_driver) {
		mod_log("i8042 PS/2 driver bound to %s; press keys to log scancodes\n",
				bound_device->name);
		i8042_test_loop();
	} else {
		mod_log("driver registered; no i8042 controller bound\n");
	}
	return 0;
#endif
}

static struct axmod_info module_info
	__attribute__((section(".aurix.mod"), used)) = {
		.name = "i8042_ps2",
		.desc = "i8042 PS/2 controller driver",
		.author = "Jozef Nagy",
		.mod_init = i8042_init,
		.mod_exit = NULL,
	};
