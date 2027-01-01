# Kernel API

This page is the short map to Aurix's kernel interfaces. The C declarations are
in [`kernel/include/`](../kernel/include/); the more complete header-by-header
overview, including subsystem-facing function contracts, is in the
[kernel API reference](kernel-api-reference.md).

## Scope and stability

These are primarily **kernel-internal C APIs**. They are not a stable
userspace ABI. The syscall entry and dispatcher exist, but this documentation
does not imply that every kernel operation is exposed to userspace.

The interfaces are evolving with the kernel. Check the header declaration
before relying on a detail not stated here, especially for return values,
ownership, synchronization, and error handling.

## Subsystem map

| Area | Main interfaces |
| --- | --- |
| Boot and kernel-wide definitions | `boot/axprot.h`, `boot/args.h`, `aurix.h`, `config.h` |
| Physical, virtual, and heap memory | `mm/pmm.h`, `mm/vmm.h`, `mm/heap.h`, `arch/x86_64/arch/mm/paging.h` |
| Processes, threads, and scheduling | `sys/process.h`, `sys/scheduler.h`, `sys/elf.h` |
| CPU, interrupts, and context switching | `arch/x86_64/arch/cpu/*.h`, `arch/x86_64/arch/sys/irqlock.h` |
| APIC and interrupt routing | `arch/x86_64/arch/apic/apic.h` |
| Time | `time/time.h`, `acpi/hpet.h`, `platform/generic-pc/platform/time/*.h` |
| Hardware discovery | `acpi/*.h`, `smbios/smbios.h` |
| Logging, console, panic, and tracing | `debug/*.h`, `util/kprintf.h`, `sys/panic.h`, `cpu/trace.h` |
| Kernel modules and imports | `aurix/axapi.h`, `aurix/sys/aurix/mod.h`, `sys/module.h` |
| Common utilities and tests | `lib/*.h`, `test/test.h`, `sys/types.h` |

## Typical use

Kernel code includes the specific subsystem header it needs. For example,
memory allocation is declared in `mm/heap.h`, process and thread operations in
`sys/process.h`, and scheduling operations in `sys/scheduler.h`. Architecture
and platform headers should generally be used only by code that implements or
depends on those hardware-specific facilities.

See the [API reference](kernel-api-reference.md) for the available interfaces
and important limitations in the current tree.
