/*********************************************************************************/
/* Module Name:  device.c */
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
#include <mm/heap.h>

#include <stdbool.h>

struct device_record {
	struct device *device;
	struct driver *driver;
	bool binding;
	struct device_record *next;
};

struct driver_record {
	struct driver *driver;
	struct driver_record *next;
};

static spinlock_t device_manager_lock;
static struct device_record *devices;
static struct driver_record *drivers;
static bool device_manager_initialized;
static bool binding_in_progress;
static uint64_t device_registry_generation;
static uint64_t driver_registry_generation;

void device_manager_init(void)
{
	if (device_manager_initialized) {
		warn("device manager is already initialized\n");
		return;
	}

	spinlock_init(&device_manager_lock);
	devices = NULL;
	drivers = NULL;
	binding_in_progress = false;
	device_registry_generation = 0;
	driver_registry_generation = 0;
	device_manager_initialized = true;
}

int device_register(struct device *device)
{
	if (!device_manager_initialized || !device || !device->name)
		return -1;

	struct device_record *record =
		(struct device_record *)kmalloc(sizeof(*record));
	if (!record)
		return -1;
	record->device = device;
	record->driver = NULL;
	record->binding = false;

	spinlock_acquire(&device_manager_lock);
	for (struct device_record *entry = devices; entry; entry = entry->next) {
		if (entry->device == device) {
			spinlock_release(&device_manager_lock);
			kfree(record);
			return -1;
		}
	}
	device->driver = NULL;
	record->next = devices;
	devices = record;
	device_registry_generation++;
	spinlock_release(&device_manager_lock);
	(void)driver_bind_all();
	return 0;
}

int driver_register(struct driver *driver)
{
	if (!device_manager_initialized || !driver || !driver->name ||
		!driver->match || !driver->probe)
		return -1;

	struct driver_record *record =
		(struct driver_record *)kmalloc(sizeof(*record));
	if (!record)
		return -1;
	record->driver = driver;

	spinlock_acquire(&device_manager_lock);
	for (struct driver_record *entry = drivers; entry; entry = entry->next) {
		if (entry->driver == driver) {
			spinlock_release(&device_manager_lock);
			kfree(record);
			return -1;
		}
	}
	record->next = drivers;
	drivers = record;
	driver_registry_generation++;
	spinlock_release(&device_manager_lock);
	(void)driver_bind_all();
	return 0;
}

int driver_bind_all(void)
{
	if (!device_manager_initialized)
		return -1;

	spinlock_acquire(&device_manager_lock);
	if (!devices || !drivers) {
		spinlock_release(&device_manager_lock);
		return 0;
	}
	if (binding_in_progress) {
		spinlock_release(&device_manager_lock);
		return 0;
	}
	binding_in_progress = true;
	spinlock_release(&device_manager_lock);

	int bound_count = 0;
	int probe_failures = 0;
	for (;;) {
		spinlock_acquire(&device_manager_lock);
		struct device_record *device_list = devices;
		struct driver_record *driver_list = drivers;
		uint64_t device_generation = device_registry_generation;
		uint64_t driver_generation = driver_registry_generation;
		spinlock_release(&device_manager_lock);

		for (struct device_record *device = device_list; device;
			 device = device->next) {
			spinlock_acquire(&device_manager_lock);
			if (device->driver || device->binding) {
				spinlock_release(&device_manager_lock);
				continue;
			}
			device->binding = true;
			spinlock_release(&device_manager_lock);

			for (struct driver_record *driver = driver_list; driver;
				 driver = driver->next) {
				if (!driver->driver->match(device->device))
					continue;

				int result = driver->driver->probe(device->device);
				if (result != 0) {
					error("driver %s: probe of %s failed with status %d\n",
						  driver->driver->name, device->device->name, result);
					probe_failures++;
					continue;
				}

				spinlock_acquire(&device_manager_lock);
				device->driver = driver->driver;
				device->device->driver = driver->driver;
				device->binding = false;
				spinlock_release(&device_manager_lock);
				bound_count++;
				break;
			}

			spinlock_acquire(&device_manager_lock);
			device->binding = false;
			spinlock_release(&device_manager_lock);
		}

		spinlock_acquire(&device_manager_lock);
		bool registry_changed =
			device_generation != device_registry_generation ||
			driver_generation != driver_registry_generation;
		if (!registry_changed)
			binding_in_progress = false;
		spinlock_release(&device_manager_lock);
		if (!registry_changed)
			break;
	}

	return probe_failures ? -1 : bound_count;
}
