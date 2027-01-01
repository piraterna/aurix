#include <aurix/axapi.h>

#define KERNLIB_EXPORT(name)                                             \
	__attribute__((section(".axapi.exports"), used))                     \
	const struct axapi_export __axapi_export_##name = { #name, (uintptr_t)&name }

KERNLIB_EXPORT(kprintf);
KERNLIB_EXPORT(serial_kprintf);
KERNLIB_EXPORT(snprintf);
KERNLIB_EXPORT(sched_yield);
KERNLIB_EXPORT(make_child);
KERNLIB_EXPORT(device_register);
KERNLIB_EXPORT(driver_register);
KERNLIB_EXPORT(driver_bind_all);
KERNLIB_EXPORT(cpu_get_current_id);
KERNLIB_EXPORT(kmalloc);
KERNLIB_EXPORT(kfree);
KERNLIB_EXPORT(ax_mmio_map);
KERNLIB_EXPORT(ax_mmio_unmap);
KERNLIB_EXPORT(get_ms);
KERNLIB_EXPORT(sleep_ms);
KERNLIB_EXPORT(streq);
KERNLIB_EXPORT(memset);
KERNLIB_EXPORT(strlen);
KERNLIB_EXPORT(memcpy);
KERNLIB_EXPORT(ax_pci_config_read);
KERNLIB_EXPORT(ax_pci_config_write);
KERNLIB_EXPORT(ax_pci_enumerate);

#if defined(__x86_64__)
KERNLIB_EXPORT(ax_inb);
KERNLIB_EXPORT(ax_outb);
KERNLIB_EXPORT(ax_inw);
KERNLIB_EXPORT(ax_outw);
KERNLIB_EXPORT(ax_indw);
KERNLIB_EXPORT(ax_outdw);
KERNLIB_EXPORT(ax_io_wait);
KERNLIB_EXPORT(ax_irq_register);
KERNLIB_EXPORT(ax_irq_unregister);
#endif
