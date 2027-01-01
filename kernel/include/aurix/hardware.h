#ifndef _AURIX_HARDWARE_H
#define _AURIX_HARDWARE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AURIX_DEVICE_BUS_PCI 1
#define AURIX_DEVICE_BUS_PLATFORM 2
#define AURIX_PCI_BAR_COUNT 6

typedef void (*aurix_irq_handler_t)(void *context);

struct aurix_pci_device_info {
	uint8_t bus;
	uint8_t device;
	uint8_t function;
	uint16_t vendor_id;
	uint16_t device_id;
	uint8_t revision;
	uint8_t prog_if;
	uint8_t subclass;
	uint8_t class_code;
	uint8_t header_type;
	uint8_t interrupt_line;
	uint8_t interrupt_pin;
	uint32_t bars[AURIX_PCI_BAR_COUNT];
};

struct aurix_i8042_platform_data {
	uint16_t data_port;
	uint16_t status_port;
	uint8_t irq;
};

typedef bool (*aurix_pci_enumerate_callback)(
	const struct aurix_pci_device_info *device, void *context);

struct device;
struct driver;

struct device {
	const char *name;
	uint32_t bus_type;
	void *bus_data;
	void *driver_data;
	struct driver *driver;
};

struct driver {
	const char *name;
	bool (*match)(const struct device *device);
	int (*probe)(struct device *device);
	void (*remove)(struct device *device);
};

#endif
