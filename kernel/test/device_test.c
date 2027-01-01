/*********************************************************************************/
/* Module Name:  device_test.c */
/* Project:      AurixOS */
/*                                                                               */
/* Copyright (c) 2024-2026 Jozef Nagy */
/*                                                                               */
/* This source is subject to the MIT License. */
/* See License.txt in the root of this repository. */
/* All other rights reserved. */
/*********************************************************************************/

#include <config.h>

#ifdef CONFIG_COMPILE_TESTS

#include <aurix/axapi.h>
#include <test/test.h>

#include <stddef.h>

#if defined(__x86_64__)
static size_t pci_probe_count;
static size_t pci_enumerated_count;

static bool count_pci_device(const struct aurix_pci_device_info *info,
							 void *context)
{
	(void)info;
	size_t *count = (size_t *)context;
	(*count)++;
	return true;
}

static bool pci_driver_matches(const struct device *device)
{
	return device->bus_type == AURIX_DEVICE_BUS_PCI;
}

static int pci_driver_probe(struct device *device)
{
	TEST_ASSERT(device->bus_data != NULL);
	pci_probe_count++;
	return 0;
}

static struct driver pci_test_driver = {
	.name = "pci-test-driver",
	.match = pci_driver_matches,
	.probe = pci_driver_probe,
};
#endif

static int test_device_driver_marker;

static bool test_driver_matches(const struct device *device)
{
	return device->bus_type == 0xA11;
}

static int test_device_probe(struct device *device)
{
	device->driver_data = &test_device_driver_marker;
	return 0;
}

static struct driver test_device_driver = {
	.name = "device-manager-test-driver",
	.match = test_driver_matches,
	.probe = test_device_probe,
};

static struct device test_device = {
	.name = "device-manager-test-device",
	.bus_type = 0xA11,
};

static void device_manager_test(void)
{
#if defined(__x86_64__)
	pci_enumerated_count = 0;
	TEST_ASSERT(ax_pci_enumerate(count_pci_device,
								 &pci_enumerated_count) >= 0);
	TEST_ASSERT(driver_register(&pci_test_driver) == 0);
	TEST_ASSERT(pci_probe_count == pci_enumerated_count);
#endif

	TEST_ASSERT(driver_register(&test_device_driver) == 0);
	TEST_ASSERT(device_register(&test_device) == 0);
	TEST_ASSERT(test_device.driver == &test_device_driver);
	TEST_ASSERT(test_device.driver_data == &test_device_driver_marker);
}

void device_tests_run(void)
{
	test_run("device manager and PCI reporting", device_manager_test);
}

#endif
