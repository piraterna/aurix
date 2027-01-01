AXAPI_SYM(int, kprintf, (const char *, ...))
AXAPI_SYM(int, serial_kprintf, (const char *, ...))
AXAPI_SYM(int, snprintf, (char *, size_t, const char *, ...))

AXAPI_SYM(void, sched_yield, (void))

AXAPI_SYM(int, make_child, (void (*entry)(void)))
AXAPI_SYM(int, make_child_ex, (void (*entry)(void), uint64_t flags))

AXAPI_SYM(uint8_t, cpu_get_current_id, (void))

AXAPI_SYM(void *, kmalloc, (size_t size))
AXAPI_SYM(void, kfree, (void *ptr))

AXAPI_SYM(uint8_t, ax_inb, (uint16_t port))
AXAPI_SYM(void, ax_outb, (uint16_t port, uint8_t val))
AXAPI_SYM(uint16_t, ax_inw, (uint16_t port))
AXAPI_SYM(void, ax_outw, (uint16_t port, uint16_t val))
AXAPI_SYM(uint32_t, ax_indw, (uint16_t port))
AXAPI_SYM(void, ax_outdw, (uint16_t port, uint32_t val))
AXAPI_SYM(void, ax_io_wait, (void))

AXAPI_SYM(int, ax_mmio_map, (uint64_t physical_address, size_t size, void **mapping_out))
AXAPI_SYM(int, ax_mmio_unmap, (void *mapping))

AXAPI_SYM(int, ax_irq_register, (uint8_t irq, aurix_irq_handler_t handler, void *context))
AXAPI_SYM(int, ax_irq_unregister, (uint8_t irq, aurix_irq_handler_t handler, void *context))

AXAPI_SYM(int, ax_pci_config_read, (uint8_t bus, uint8_t device, uint8_t function, uint16_t offset, uint8_t width, uint32_t *value_out))
AXAPI_SYM(int, ax_pci_config_write, (uint8_t bus, uint8_t device, uint8_t function, uint16_t offset, uint8_t width, uint32_t value))
AXAPI_SYM(int, ax_pci_enumerate, (aurix_pci_enumerate_callback callback, void *context))

AXAPI_SYM(int, device_register, (struct device * dev))
AXAPI_SYM(int, driver_register, (struct driver * drv))
AXAPI_SYM(int, driver_bind_all, (void))

AXAPI_SYM(uint64_t, get_ms, (void))
AXAPI_SYM(void, sleep_ms, (uint64_t ms))

AXAPI_SYM(int, streq, (const char *, const char *))
AXAPI_SYM(void *, memset, (void *, int, size_t))
AXAPI_SYM(size_t, strlen, (const char *))
AXAPI_SYM(void *, memcpy, (void *restrict, const void *restrict, size_t))
