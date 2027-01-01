# Kernel API reference

This is a concise guide to the interfaces declared in `kernel/include/`.
Function signatures and constants are authoritative in the linked headers.
Unless stated otherwise, these interfaces are for kernel code, not user
programs.

## Subsystem-facing function contracts

The following describes the callable interfaces most useful across subsystem
boundaries. Low-level inline CPU instructions are noted separately; none of
these contracts define a stable userspace ABI.

### Physical memory

Declared in [`mm/pmm.h`](../kernel/include/mm/pmm.h).

| Function | Contract |
| --- | --- |
| `pmm_init()` | Initialize the physical allocator from the boot memory map. Invalid boot memory data can panic. |
| `pmm_finish_init()` | Add higher physical memory ranges after the kernel's direct map is available. |
| `pmm_reclaim_bootparms()` | Return bootloader- and ACPI-reclaimable whole pages to the allocator and update the boot map entries. |
| `palloc(pages)` | Allocate and zero a contiguous physical page run; return its physical base, or `NULL` on allocation failure. |
| `pfree(ptr, pages)` | Release allocated physical pages at the physical, page-aligned base. The caller must pass the matching run size. Invalid ranges may panic; invalid alignment or zero length is logged and ignored. |
| `pmm_free_pages()` | Return the current free-page count. |
| `pmm_used_pages()` | Return the current used-page count. |
| `pmm_usable_pages()` | Return the total pages marked usable by the boot map, including pages not necessarily free yet. |

### Page maps and virtual regions

Declared in [`mm/vmm.h`](../kernel/include/mm/vmm.h) and the x86_64 paging
header. Passing a null `pagetable *` to page-map operations selects `kernel_pm`.

| Function | Contract |
| --- | --- |
| `paging_init()` | Build and activate the kernel page map and direct mappings. Returns `false` on initialization failure. |
| `create_pagemap()` | Allocate a new address-space root and copy the kernel half of the current page map; returns `NULL` on failure. |
| `destroy_pagemap(pm)` | Destroy a non-kernel, inactive page map and its page-table pages. It does not release mapped leaf data pages; unmap/release those separately. |
| `map_page(pm, virt, phys, flags)` | Map one virtual page to a page-aligned physical page. Returns `true` on success. |
| `map_pages(pm, virt, phys, size, flags)` | Map a byte range, rounded to page boundaries. Returns `true` on success; if a later page fails, earlier mappings can remain installed. Use page-aligned ranges where possible. |
| `unmap_page(pm, virt)` | Remove one virtual mapping; returns whether that page was present and removed. |
| `unmap_pages(pm, virt, size)` | Remove every page covered by the byte range. Returns `false` if any page could not be unmapped; other pages in the range may still have been removed. |
| `vinit(pm, start)` | Create a virtual-region context using `pm` (or `kernel_pm` when null), with allocation search beginning at `start`. Returns `NULL` if invalid or allocation fails. |
| `vdestroy(ctx)` | Unmap all present regions in `ctx`, free physical pages owned by those regions, then destroy the context. Do not use `ctx` afterward. |
| `valloc(ctx, pages, flags)` | Find a gap, reserve it, allocate backing pages, and map them. Returns the virtual base or `NULL`. `VALLOC_NO_PRESENT` reserves address space without backing pages. |
| `vreserve(ctx, vaddr, pages, flags)` | Reserve an exact page-aligned range without mapping it. Returns `vaddr` or `NULL` if invalid/overlapping/unavailable. |
| `vallocatv(ctx, vaddr, pages, flags)` | Allocate and map owned pages at an exact virtual base; with `VALLOC_NO_PRESENT`, reserve only. Returns the base or `NULL`. |
| `vallocatp(ctx, pages, flags, phys)` | Find a virtual gap and map caller-supplied physical pages there. Returns the virtual base or `NULL`; the region does not own those pages, so the caller retains responsibility for them. |
| `vadd(ctx, vaddr, paddr, pages, flags)` | Map caller-supplied physical pages at an exact virtual base. Returns `vaddr` or `NULL`; the caller retains physical-page ownership. |
| `vfree(ctx, ptr)` | Release the entire region only when `ptr` is exactly its base. Returns backing pages only when the region owns them. No-op for null, invalid, or interior pointers. |
| `vfree_range(ctx, vaddr, pages)` | Remove a page-aligned subrange of a region, splitting the region record when needed; owned physical pages in that range are returned to the PMM. |
| `vget(ctx, vaddr)` | Return the region containing `vaddr`, or `NULL`. The returned region pointer is borrowed; avoid retaining it across concurrent region changes. |
| `vget_phys(pm, virt)` | Return the physical address corresponding to `virt`, including its page offset, or zero when unmapped/invalid. |
| `vget_flags(pm, virt)` | Return the mapped page flags, or zero when unmapped/invalid. |

### Kernel heap

Declared in [`mm/heap.h`](../kernel/include/mm/heap.h).

| Function | Contract |
| --- | --- |
| `heap_init(ctx)` | Initialize the heap with `ctx` as its active virtual context. Initialization is one-shot; null or repeated initialization is logged and ignored. |
| `heap_switch_ctx(ctx)` | Set the heap's active allocation context. Null contexts and calls before initialization are ignored with a warning. |
| `kmalloc(size)` | Allocate at least `size` bytes from the active context; returns `NULL` for zero size or allocation failure. |
| `kfree(ptr)` | Free a pointer previously returned by the heap allocator. Null is allowed; invalid or already-freed pointers are logged and ignored. |
| `krealloc(ptr, size)` | Resize an allocation, preserving up to the smaller of old/new sizes. `NULL` acts like `kmalloc`; size zero frees and returns `NULL`; on allocation failure, the old allocation remains valid. |

### Processes and threads

Declared in [`sys/process.h`](../kernel/include/sys/process.h). Creation
functions return `NULL` on failure. Creating a process/thread does not by itself
enqueue its thread on the scheduler.

| Function | Contract |
| --- | --- |
| `process_manager_init()` | Initialize process tracking and create the kernel/init process. Intended for boot-time setup. |
| `process_manager_init_process()` | Return the kernel/init process pointer; this is a borrowed pointer, not a new reference. |
| `process_create_elf(parent, image, size, argv, envp)` | Validate/load an ELF64 image into a new user address space and build its initial user stack. A null parent selects init. Returns a created process; caller must add its main thread to the scheduler when ready. |
| `process_create_kernel_thread(parent, name, entry, argument)` | Create a kernel process with one kernel thread starting at `entry(argument)`. A null parent selects init; the thread is not automatically scheduled. |
| `process_thread_create(process, entry, user_stack, argument)` | Allocate and attach a thread to an existing process. A nonzero user stack creates a user thread context; zero creates a kernel-thread context. Does not enqueue the thread. |
| `process_thread_create_with_stack(process, entry, user_stack, argument, cpu)` | Create a thread as above and set its initial CPU and affinity to `cpu`. Pass a valid CPU index. |
| `process_clone(parent, flags, entry, stack, argument)` | Create a child process object with one thread. `CLONE_VM` shares the address space, `CLONE_SIGHAND` shares signal state, and `CLONE_THREAD` assigns the parent's TGID; it still creates a separate process object. Without `CLONE_VM`, address-space copying is eager, not COW. Other declared clone flags are not currently implemented. The returned thread is not automatically enqueued. |
| `process_exec(process, image, size, argv, envp)` | Replace a single-threaded, non-zombie process's address space and main-thread user context with a loaded ELF image. Returns the same process on success, `NULL` on failure; it does not support a multi-threaded exec transition. |
| `process_exit(process, status)` | Mark a process zombie, reparent its children, and request removal of its threads from scheduling. Does not immediately free the process. |
| `process_thread_exit(thread, status)` | Remove a thread from scheduling and record its status; when all process threads have exited, mark the process zombie. |
| `process_thread_exit_current(status)` | Exit the current thread and schedule another context; normally does not return to the exiting thread. |
| `process_wait(parent, pid, status, options)` | Find/reap a matching zombie child (`pid == -1` matches any child) and return its PID, copying its exit code when `status` is non-null. It returns immediately rather than sleeping: `0` for no zombie with `PROCESS_WNOHANG`, or a negative error (currently `-ECHILD` for null parent and `-EAGAIN` otherwise). Only `PROCESS_WNOHANG` is implemented. |
| `process_reap(process)` | Detach and release a zombie process after its threads are no longer current or queued. Returns `false` for null/already-reaped/current-local cases; may spin while waiting for remote detachment. |
| `process_acquire(pid)` | Look up a live, unreaped process and increment its reference count; returns `NULL` if not found. Pair a successful result with `process_release()`. |
| `process_find(pid)` | Alias for `process_acquire()`; the returned pointer owns a reference. |
| `process_release(process)` | Drop a reference obtained from process lookup/acquire. Frees the object only after it has been reaped and its reference count reaches zero. |
| `process_current()` | Return the process recorded as current on this CPU. Borrowed pointer; does not acquire a reference. |
| `process_set_current(process)` | Update the current-process bookkeeping for this CPU. Does not perform a context switch. |
| `process_signal_send(process, signal)` | Set the pending bit for signal numbers `1` through `PROCESS_SIGNAL_COUNT - 1`. Repeated sends coalesce into that bit. This records pending state; it does not deliver a handler. |
| `process_signal_clear(process, signal)` | Clear the pending bit for a valid signal number. Returns `false` for invalid input or missing signal state. |
| `process_signal_pending(process, signal)` | Test whether a valid signal number is pending; invalid input/missing state returns `false`. |
| `process_set_name(process, name)` | Copy a name into the process record, truncated to fit. Null arguments are ignored. |

`elf64_load(image, size, pagemap, entry_out)` in
[`sys/elf.h`](../kernel/include/sys/elf.h) loads supported ELF64 loadable
segments into the supplied page map and writes the entry point on success.
Returns `false` for invalid/unsupported images or mapping/allocation failure.
It does not create a process, set up a stack, or guarantee rollback of already
mapped segments on every later failure.

### Scheduler

Declared in [`sys/scheduler.h`](../kernel/include/sys/scheduler.h). Time
deadlines are absolute nanoseconds in the kernel time source unless noted.
These APIs are kernel scheduler interfaces, not an assurance of a stable EEVDF
implementation.

| Function | Contract |
| --- | --- |
| `scheduler_init()` | Initialize runqueues, transition/sleep locks, per-CPU idle threads, and scheduler state. Call after process-manager initialization. |
| `scheduler_ready()` | Return whether scheduler initialization completed. |
| `scheduler_thread_add(thread)` | Mark an eligible thread ready and enqueue it on an allowed CPU. Returns `false` if invalid, already queued, ineligible, or enqueue fails. |
| `scheduler_thread_remove(thread)` | Mark a thread exited and remove it from run/sleep queues. Returns whether the state/queue transition succeeded. |
| `scheduler_thread_sleep(thread, wakeup_ns)` | Remove a thread from runnable scheduling and mark it sleeping. A nonzero deadline is an absolute wake time; zero means no timeout. Returns `false` if the transition fails. |
| `scheduler_thread_wake(thread)` | Move a sleeping/blocked thread to ready state and enqueue it. Returns `false` if it was not wakeable or enqueue failed. |
| `scheduler_thread_yield(thread)` | Requeue a scheduler-managed thread with updated virtual-runtime accounting. Use `scheduler_yield()` for the current thread. Returns `false` if the transition cannot be made. |
| `scheduler_block_current(wakeup_ns)` | Block the current non-idle thread. A finite nonzero deadline enables timed wakeup; zero or `UINT64_MAX` means indefinite blocking. Schedules another thread and returns whether blocking began. |
| `scheduler_schedule()` | Account the current thread, choose the next eligible thread, update CPU/process state, and switch context when the selection changes. |
| `scheduler_yield()` | Charge the current thread a slice and invoke scheduling. No-op for absent/idle current thread. |
| `scheduler_tick(now_ns)` | Account timer time, flag expired slices, wake expired sleepers, and periodically request balancing. Called from timer context. |
| `scheduler_reschedule_request()` | Set the local CPU's reschedule-pending flag; it does not itself switch context. |
| `scheduler_preemption_disable()` / `scheduler_preemption_enable()` | Disable/enable scheduler preemption on the current CPU. This is a boolean switch, not a nesting counter. |
| `scheduler_preemption_enabled()` | Return the current CPU's preemption-enabled state. |
| `scheduler_pick_next(cpu)` | Remove and return the next eligible thread and mark it running; does not by itself switch hardware context. |
| `scheduler_peek_next(cpu)` | Return the runqueue's heap-head candidate without removing it; `NULL` on invalid CPU or empty/unavailable queue. |
| `scheduler_current(cpu)` | Return the thread recorded current on `cpu`, or `NULL` for an invalid CPU. Borrowed pointer. |
| `scheduler_set_current(cpu, thread)` | Update current-thread bookkeeping only. Internal coordination helper; does not switch context. |
| `scheduler_thread_is_current(thread)` | Test whether a thread is recorded current on any active CPU. |
| `scheduler_thread_is_detached(thread)` | Test that a thread is not current, queued, or linked in the sleep queue. Null is considered detached. |
| `scheduler_preempt_pending(cpu)` | Return whether the CPU has a pending reschedule request. |
| `scheduler_thread_state_transition(thread, expected, next)` | Atomically transition a thread only if its state equals `expected`; returns whether the transition occurred. |
| `scheduler_set_affinity(thread, affinity)` | Restrict a thread to active CPUs selected by the bitmask. Rejects an empty/out-of-range mask and migration of a currently running thread away from its CPU. |
| `scheduler_cpu_affinity(thread)` | Return a thread's affinity mask, or zero for null. |
| `scheduler_cpu_load(cpu)` | Return the queued thread count, or `UINT32_MAX` for invalid CPU/lock failure. |
| `scheduler_balance()` | Attempt to move one eligible queued thread from the busiest to the least-loaded CPU while respecting affinity. |
| `scheduler_wake_cpu(cpu)` | Send a reschedule/wakeup IPI to an active CPU. |
| `scheduler_cpu_count()` | Return the active CPU count capped by `CONFIG_CPU_MAX_COUNT`. |
| `scheduler_get_stats()` | Return a snapshot of scheduler operation counters. |
| `scheduler_get_invariants()` | Return counts and invariant-violation measurements for queues/current threads. |
| `scheduler_validate_invariants()` | Return `true` when the currently checked queue, affinity, and current-thread invariants pass. |
| `scheduler_note_syscall(thread)` | Mark the supplied thread as having entered a syscall; null is ignored. |
| `scheduler_debug_invariants()` / `scheduler_debug_thread(thread, cpu)` / `scheduler_debug_dump()` | Emit scheduler state to the configured logging sinks; diagnostic use only. |
| `scheduler_stress_test(iterations)` | Test helper that creates, mutates, and exits kernel threads, then returns counts/failures. Not a normal runtime scheduling API. |
| `scheduler_irq_preempt(frame)` | Interrupt-path hook used by the x86_64 timer/IRQ entry. Do not call from ordinary subsystem code. |
| `scheduler_idle_loop()` | Per-CPU idle loop; does not return. |

### Time

Declared in [`time/time.h`](../kernel/include/time/time.h).

| Function | Contract |
| --- | --- |
| `time_register(funcs)` | Install calendar-time callbacks. Register a complete callback set before calling `time_get()`. |
| `time_get()` | Read the complete calendar value through the registered callbacks; requires a complete callback set. |
| `time_get_hour()` / `time_get_minute()` / `time_get_second()` / `time_get_day()` / `time_get_month()` / `time_get_year()` / `time_get_weekday()` | Read one calendar field. Register a complete callback set before use; individual getters have limited missing-callback guards. |
| `get_ns()` | Return the current monotonic time in nanoseconds using the available platform source; currently returns zero if no source is initialized. |
| `get_ms()` | Return `get_ns()` converted to milliseconds. |
| `sleep_ms(ms)` | Busy-wait for at least the requested interval; it does not block the current thread. |

### Interrupt, architecture, and module integration

- `parse_boot_args(args)` parses the supplied boot-argument string and updates
  boot configuration.
- The internal `irq_install(irq, callback, ctx)` and `irq_remove(irq, callback,
  ctx)` functions in
  [`arch/x86_64/arch/cpu/irq.h`](../kernel/include/arch/x86_64/arch/cpu/irq.h)
  manage callbacks for legacy IRQ numbers 0–15. Multiple callbacks may share a
  line. Callbacks run in interrupt context and must not block. Removal waits for
  in-flight callbacks, so it must be called from thread context, never from the
  callback being removed. `irq_dispatch()` is the interrupt-entry dispatch
  helper; modules should use the exported AXAPI wrappers described below.
- `x86_64_syscall_init()` configures the x86_64 syscall MSRs.
  `x86_64_syscall_dispatch(id, a1...a6)` dispatches the current syscall number
  and arguments; the currently implemented syscall IDs are kernel-specific and
  are not a documented userspace ABI.
- `acpi_init(rsdp_addr)` starts ACPI discovery and invokes HPET/MADT
  initialization. Its current implementation returns `true` even when optional
  tables are missing; it is not a full ACPI validity result. `find_sdt(sig)`
  returns a checksum-valid table matching the four-byte signature or `NULL`.
  `acpi_madt_init()` parses processor/controller entries;
  `get_actual_cpus()` counts enabled MADT processors or returns zero if MADT is
  unavailable.
- `acpi_hpet_init()` discovers and enables HPET when available.
  `hpet_get_ns()` returns its current nanosecond counter (zero if unavailable),
  `hpet_is_initialized()` reports availability, and `hpet_nsleep()` /
  `hpet_msleep()` busy-wait for the requested interval. `hpet_usleep()` is
  declared in the header but currently has no implementation.
- `apic_init()` and `apic_cpu_init(cpu_id)` initialize APIC state.
  `apic_timer_init(hz)` calibrates/starts the local timer,
  `apic_timer_arm_ns(ns)` arms a one-shot interval, and `apic_timer_stop()`
  masks/stops it. `apic_timer_handler()` is the timer interrupt hook.
  `apic_timer_calibrate(hz)` recalibrates the local timer. `apic_send_eoi()`
  acknowledges the local APIC interrupt. `apic_msr_read/write()`,
  `lapic_read/write()`, and `ioapic_read/write()` access hardware registers;
  callers must provide valid registers. `ioapic_write_red()` programs one
  redirection entry from the supplied GSI, vector, delivery, polarity, trigger,
  and destination values.
- `smp_init()` starts available secondary processors; `cpu_early_init()` and
  `cpu_init()` perform architecture/platform CPU setup. These are boot-order
  operations, not general runtime calls.
- `cpu_get_current()` / `cpu_get_current_id()` return the current CPU record or
  its index. `cpu_init_mp()` invokes SMP initialization.
- `gdt_init()` / `idt_init()` initialize descriptor tables;
  `gdt_set_kernel_stack(rsp0)` updates the current CPU's privilege-transition
  stack; `idt_set_desc()` and `gdt_set_entry()` configure individual entries.
- `switch_thread_context(prev, next)` / `switch_task(prev, next)` are
  architecture context-switch primitives. Use the scheduler-facing operations
  rather than calling them directly from a subsystem.
- `platform_timekeeper_init()` installs the platform calendar source;
  `platform_set_time(time)` sets it. PIT setup/control functions in
  [`platform/generic-pc/platform/time/pit.h`](../kernel/include/platform/generic-pc/platform/time/pit.h)
  are `pit_init(hz)`, `pit_reload()`, `pit_set_freq(hz)`, and `pit_set_div(div)`;
  `pit_is_initialized()`, `pit_get_hz()`, and `pit_get_ticks()` query state.
- `smbios_init(addr)` parses the firmware SMBIOS entry point.
- `serial_init()`, `serial_send()`, `serial_sendbuf()`, and `serial_sendstr()`
  initialize or write to the serial console. `port_sendstr()` writes to a
  caller-selected I/O port.
- `axapi.h` exposes module imports generated by `axapi_defs.inc`, including
  allocator/time/formatting helpers, CPU ID and x86_64 port-I/O helpers, and
  basic memory/string functions. The `kernlib` archive is an import library:
  modules link only the import records they use. At boot, the x86_64 ELF module
  loader applies `R_X86_64_RELATIVE` relocations, resolves each import against
  the kernel's `.axapi.exports` table, and rejects modules with unsupported
  relocations or unresolved symbols. Dependencies, ELF interpreters, and TLS
  are not supported. The module manager records `PENDING`, `LOADING`,
  `LOADED`, or `FAILED` state by boot filename; `LOADING` covers execution of
  `mod_init`, and a nonzero return is logged and recorded as a failure.
  `module_manager_get_state()` exposes the state and init return value. The
  current exported set is defined in `kernlib/exports.c`; declared imports not
  in that set cannot be used. `struct axmod_info` in `mod.h`
  supplies module metadata and optional init/exit callbacks; module unloading
  and exit callbacks are not implemented.

### Synchronization

Declared inline in [`aurix/sys/spinlock.h`](../kernel/include/aurix/sys/spinlock.h)
and, for x86_64, [`arch/x86_64/arch/sys/irqlock.h`](../kernel/include/arch/x86_64/arch/sys/irqlock.h).

- `spinlock_init(lock)` initializes a lock; `spinlock_acquire(lock)` spins until
  acquired; `spinlock_release(lock)` unlocks it; `spinlock_try_acquire(lock)`
  returns immediately with whether it acquired the lock; `spinlock_held(lock)`
  reports whether it currently appears locked.
- `irqlock_init(lock)` initializes an IRQ-safe lock. `irqlock_acquire()` saves
  and disables local interrupts before acquiring; `irqlock_release()` restores
  the saved interrupt state. `irqlock_try_acquire()` returns whether it
  acquired the lock, restoring interrupt state on failure.
- `save_if()` reads the local interrupt-enable flag; `restore_if(state)`
  restores that flag. These helpers are x86_64-only.

### Logging and diagnostics

- `log_init()` / `log_early_init()` initialize normal/early logging.
  `log_sink_register(id, sink)` and `log_sink_unregister(id)` attach or remove
  sinks; `log_set_level()` and `log_set_flags()` configure them.
- `log_write(level, func, fmt, ...)` and `log_vwrite(...)` write a formatted
  record. The `critical()`, `error()`,
  `warn()`, `info()`, `debug()`, `trace()`, and `test()` macros supply the
  function name automatically.
- `kprintf()`, `serial_kprintf()`, and `kcon_kprintf()` write formatted kernel,
  serial, or console output. `snprintf()` writes at most the supplied buffer
  size. `klog_sink()`, `klog_get_size()`, and `klog_read_at()` expose the
  in-memory log buffer.
- `kpanic()` / `kpanicf()` report a fatal kernel error and do not return;
  `kpanic_nohalt()` reports without the normal halt path.
- `ksym_lookup()` and `trace_lookup_symbol()` resolve an address to a symbol.
  They return `true` when the address resolves and write the symbol name and
  base address to non-null output pointers. `stack_trace()` traces the current
  stack; `stack_trace_from()` traces from the supplied page map and frame
  pointer, up to the requested depth.
- With `CONFIG_COMPILE_TESTS`, `test_run(name, fn)` runs a test,
  `test_fail(expression, file, line)` reports a failed assertion and panics,
  `TEST_ASSERT(expr)` invokes it on failure, and `kernel_tests_run()` runs the
  registered kernel suite. The `assert()` macro in `debug/assert.h` similarly
  reports a failed kernel assertion.

### Shared utility functions

- `memcpy()`, `memmove()`, and `memset()` provide the usual byte-copy, overlap-
  safe move, and fill operations; `memcmp()` compares byte ranges.
- `strcmp()` / `strncmp()` compare NUL-terminated strings; `streq()` returns
  whether two strings are equal.
- `strlen()` counts bytes before NUL; `strcpy()` / `strncpy()` copy strings;
  `strcat()` appends a string. As with their C-library counterparts, the
  destination must have sufficient space.
- `strchr()` / `strrchr()` find the first/last matching character;
  `strspn()` counts an initial span of accepted characters.
- `strtok()` and `strtok_r()` split mutable strings on delimiter characters;
  use `strtok_r()` when reentrant state is needed. `strdup()` allocates a copy
  from the kernel heap. `strtoull()` parses an unsigned integer in the selected
  base.
- `bitmap_set()`, `bitmap_clear()`, and `bitmap_get()` set, clear, and query a
  bit in a caller-owned byte array.
- x86_64 inline helpers in `arch/x86_64/arch/cpu/cpu.h` include
  `cpu_enable_interrupts()`, `cpu_disable_interrupts()`, `cpu_halt()`,
  `cpu_nop()`, and `cpu_spinwait()`; `cpuid()`; `read_cr0/2/3/4/8()` and
  `write_cr0/2/3/4/8()`; `inb/outb/inw/outw/indw/outdw()`; `io_wait()`,
  `invlpg()`, and `rdmsr()/wrmsr()`. These are privileged hardware primitives;
  use them only in appropriate architecture code.

## Boot and kernel-wide definitions

- [`boot/axprot.h`](../kernel/include/boot/axprot.h) defines the Aurix boot
  parameter, memory map, module, and framebuffer structures.
- [`boot/args.h`](../kernel/include/boot/args.h) declares boot argument parsing.
- [`aurix.h`](../kernel/include/aurix.h) exposes kernel-wide version/build
  definitions, `hhdm_offset`, `kvctx`, and physical/virtual address macros.
- [`config.h`](../kernel/include/config.h) contains compile-time configuration.

## Memory management

- [`mm/pmm.h`](../kernel/include/mm/pmm.h): initialize the physical memory
  manager; allocate and free page runs with `palloc()` and `pfree()`; query page
  counts.
- [`mm/vmm.h`](../kernel/include/mm/vmm.h): create/destroy page maps and virtual
  contexts; map/unmap pages; reserve, allocate, query, and free virtual regions.
  `VALLOC_*` flags describe region permissions.
- [`mm/heap.h`](../kernel/include/mm/heap.h): initialize or switch heap context;
  allocate, free, and resize kernel heap objects with `kmalloc()`, `kfree()`,
  and `krealloc()`.
- [`arch/x86_64/arch/mm/paging.h`](../kernel/include/arch/x86_64/arch/mm/paging.h)
  defines x86_64 page-table types and hardware page flags.

## Processes, threads, and scheduling

- [`sys/process.h`](../kernel/include/sys/process.h) defines process/thread
  structures and states. Its API covers manager initialization, ELF and kernel
  thread creation, clone/exec, exit/wait/reap, process lookup and references,
  thread creation/exit, and basic signal operations. Clone and wait options are
  declared as `CLONE_*` and `PROCESS_W*` constants.
- [`sys/elf.h`](../kernel/include/sys/elf.h) provides ELF64 header definitions
  and `elf64_load()` for loading an image into a page map.
- [`sys/scheduler.h`](../kernel/include/sys/scheduler.h) exposes thread
  enqueue/removal, sleep/wake/yield, scheduling and timer ticks, preemption,
  affinity, CPU load/balancing, and scheduler statistics/invariant helpers.
  The current scheduler is evolving; these declarations do not promise a
  production-stable scheduling policy.
- [`arch/x86_64/arch/cpu/switch.h`](../kernel/include/arch/x86_64/arch/cpu/switch.h)
  declares the x86_64 context-switch entry points.
- [`arch/x86_64/arch/cpu/syscall.h`](../kernel/include/arch/x86_64/arch/cpu/syscall.h)
  declares syscall initialization and dispatch. It is an architecture entry
  interface, not a complete userspace syscall specification.

## CPU, interrupts, and synchronization

- [`cpu/cpu.h`](../kernel/include/cpu/cpu.h) declares generic early and normal
  CPU initialization.
- [`arch/x86_64/arch/cpu/cpu.h`](../kernel/include/arch/x86_64/arch/cpu/cpu.h)
  defines x86_64 CPU information, interrupt frames, CPU lookup, and low-level
  CPU/register/port-I/O helpers.
- [`arch/x86_64/arch/cpu/gdt.h`](../kernel/include/arch/x86_64/arch/cpu/gdt.h)
  and [`arch/x86_64/arch/cpu/idt.h`](../kernel/include/arch/x86_64/arch/cpu/idt.h)
  declare descriptor-table initialization and setup.
- [`arch/x86_64/arch/cpu/irq.h`](../kernel/include/arch/x86_64/arch/cpu/irq.h)
  declares callback installation, removal, and dispatch by interrupt vector.
- [`arch/x86_64/arch/cpu/smp.h`](../kernel/include/arch/x86_64/arch/cpu/smp.h)
  declares multiprocessor startup.
- [`aurix/sys/spinlock.h`](../kernel/include/aurix/sys/spinlock.h) provides
  inline spinlock init/acquire/release/try-acquire operations.
- [`arch/x86_64/arch/sys/irqlock.h`](../kernel/include/arch/x86_64/arch/sys/irqlock.h)
  provides x86_64 interrupt-state-preserving lock operations.
- [`arch/aarch64/arch/cpu/cpu.h`](../kernel/include/arch/aarch64/arch/cpu/cpu.h)
  is currently a placeholder header; it does not expose a comparable CPU API.

## Hardware APIs for modules

The module-facing declarations and public data structures are in
[`aurix/axapi.h`](../kernel/include/aurix/axapi.h),
[`aurix/axapi_defs.inc`](../kernel/include/aurix/axapi_defs.inc), and
[`aurix/hardware.h`](../kernel/include/aurix/hardware.h). Successful calls
return `0` unless noted; negative values indicate failure.

| API | Contract and limitations |
| --- | --- |
| `ax_inb/outb/inw/outw/indw/outdw()` and `ax_io_wait()` | x86 port-I/O operations. They are privileged and only exported on x86_64. |
| `ax_mmio_map(physical_address, size, &mapping)` | Map a physical MMIO range with uncached page attributes. The page-rounded range must be contained in a boot memory-map entry marked reserved or ACPI mapped I/O. The returned pointer includes the original page offset; unmap it with the exact pointer using `ax_mmio_unmap(mapping)`. |
| `ax_irq_register(irq, handler, context)` | Register a shared legacy IRQ handler for IRQ 0–15. The callback takes `context` and runs in interrupt context; it must be short and nonblocking. |
| `ax_irq_unregister(irq, handler, context)` | Remove that registration and wait for in-flight handlers. Call from thread context, not from an IRQ callback. IRQ APIs are currently exported only on x86_64. |
| `ax_pci_config_read(bus, device, function, offset, width, &value)` / `ax_pci_config_write(...)` | Read/write aligned 1-, 2-, or 4-byte PCI configuration fields. Currently implemented using x86 PCI configuration mechanism #1. |
| `ax_pci_enumerate(callback, context)` | Enumerate PCI functions and pass each callback a temporary device-info record; copy the record if it must outlive the callback. Returns the number visited, or a negative value on failure. Returning `false` from the callback stops enumeration. |
| `device_register(device)` / `driver_register(driver)` | Register module-owned device/driver objects and automatically try binding registered drivers to unbound devices. Their storage and referenced strings must remain valid because unregister/module unload is not implemented. |
| `driver_bind_all()` | Retry matching registered drivers against unbound devices and invoke `probe`. A nonnegative return is the number bound; `-1` means one or more probes failed. |

PCI device records discovered during boot are registered before boot modules
are initialized. The PCI configuration and IRQ implementations are currently
x86_64-specific; although the generic device types are available elsewhere,
the current module loader itself supports x86_64 ELF modules only.

[`modules/i8042/i8042.c`](../modules/i8042/i8042.c) is a small driver example.
Generic-PC discovery registers the controller as
`AURIX_DEVICE_BUS_PLATFORM` with `aurix_i8042_platform_data`; the module
registers a driver, lets the device manager match and bind it, then registers a
keyboard IRQ handler and enables the first controller port to capture raw
scancodes. The test loop logs raw bytes to the serial log; press keys after boot
to exercise it. The default QEMU run keeps keyboard input on its PS/2 device;
a USB keyboard does not send input through this controller. The loop runs
directly in `mod_init`, so the module stays in `LOADING` while a controller is
bound. It builds as `i8042_ps2.sys`. It does not translate scancodes or expose
an input device node.

## Interrupt controllers and hardware discovery

- [`arch/x86_64/arch/apic/apic.h`](../kernel/include/arch/x86_64/arch/apic/apic.h)
  declares local APIC and I/O APIC access, initialization, EOI, timer
  calibration/arming/stopping, and redirection setup.
- [`acpi/acpi.h`](../kernel/include/acpi/acpi.h) declares ACPI initialization
  and table lookup.
- [`acpi/madt.h`](../kernel/include/acpi/madt.h) defines MADT records and
  declares MADT initialization and CPU count lookup.
- [`acpi/hpet.h`](../kernel/include/acpi/hpet.h) declares HPET initialization,
  nanosecond time queries, and busy-wait delays.
- [`smbios/smbios.h`](../kernel/include/smbios/smbios.h) defines selected
  SMBIOS records and declares SMBIOS initialization.

## Time and platform services

- [`time/time.h`](../kernel/include/time/time.h) declares timekeeper
  registration, calendar reads, monotonic millisecond/nanosecond reads, and
  `sleep_ms()`.
- [`platform/generic-pc/platform/time/time.h`](../kernel/include/platform/generic-pc/platform/time/time.h)
  declares generic-PC timekeeper initialization and setting the calendar time.
- [`platform/generic-pc/platform/time/pit.h`](../kernel/include/platform/generic-pc/platform/time/pit.h)
  declares PIT setup, reload/frequency controls, and tick queries.
- [`platform/generic-pc/platform/debug/uart.h`](../kernel/include/platform/generic-pc/platform/debug/uart.h)
  is the generic-PC UART platform interface.
- [`platform/raspi4/platform/debug/uart.h`](../kernel/include/platform/raspi4/platform/debug/uart.h)
  is currently a placeholder.

## Logging, diagnostics, and tests

- [`debug/log.h`](../kernel/include/debug/log.h) provides log levels, sink
  registration/configuration, formatted log writes, and logging macros such as
  `info()`, `warn()`, and `error()`.
- [`debug/uart.h`](../kernel/include/debug/uart.h) declares serial output
  helpers.
- [`util/kprintf.h`](../kernel/include/util/kprintf.h) declares kernel,
  serial, console, and bounded formatted printing, plus log-buffer access.
- [`sys/panic.h`](../kernel/include/sys/panic.h) declares panic functions.
- [`debug/assert.h`](../kernel/include/debug/assert.h) provides the kernel
  assertion macro.
- [`cpu/trace.h`](../kernel/include/cpu/trace.h) declares symbol lookup and
  stack-trace helpers.
- [`sys/ksyms.h`](../kernel/include/sys/ksyms.h) declares kernel symbol-table
  interfaces.
- [`test/test.h`](../kernel/include/test/test.h) declares test registration and
  assertions when `CONFIG_COMPILE_TESTS` is enabled.

## Modules and shared utilities

- [`aurix/axapi.h`](../kernel/include/aurix/axapi.h) defines the import/export
  record types and generates declarations from `aurix/axapi_defs.inc`. The
  module import library is built from this interface in `kernlib/`; the
  kernel's explicit exports are listed in [`kernlib/exports.c`](../kernlib/exports.c).
- [`sys/module.h`](../kernel/include/sys/module.h) declares boot-time loading
  of preloaded ELF modules. The current loader supports x86_64 ELF `ET_DYN`
  modules and resolves imports before scheduling their init callbacks.
- [`aurix/sys/aurix/mod.h`](../kernel/include/aurix/sys/aurix/mod.h) defines
  module metadata and init/exit callbacks. The device and driver types used by
  the AXAPI are defined in [`aurix/hardware.h`](../kernel/include/aurix/hardware.h);
  the module-facing device/driver, MMIO, IRQ, and PCI contracts are described
  in [Hardware APIs for modules](#hardware-apis-for-modules).
- [`lib/string.h`](../kernel/include/lib/string.h) declares common memory and
  string routines.
- [`lib/align.h`](../kernel/include/lib/align.h) provides alignment and
  round-up/down macros.
- [`lib/bitmap.h`](../kernel/include/lib/bitmap.h) provides inline bit set,
  clear, and query helpers.
- [`sys/types.h`](../kernel/include/sys/types.h) defines the kernel's basic
  UID/GID/mode/PID/offset/size-related types.
- [`ext/nanoprintf.h`](../kernel/include/ext/nanoprintf.h) contains the
  bundled formatting implementation.

## Important distinction

An API being declared in a header does not by itself mean it is a stable ABI,
implemented on every architecture, or exported to loadable modules. Check the
implementation and build configuration before depending on those properties.
