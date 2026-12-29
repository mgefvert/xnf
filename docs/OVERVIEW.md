# XNF kernel overview

XNF is a small educational 32-bit x86 kernel. It boots through a legacy BIOS,
enters protected mode, establishes paging and memory allocators, then runs
an interactive ring-3 command shell loaded from `boot:\cmd.x`. It is
freestanding: there is no host OS, C runtime startup, or standard library to
initialize globals, allocate memory, or print messages on its behalf.

## Things to do

Use this list when reviewing the **State of the Kernel**. Report which limits
still apply and which ones have been lifted. Start with descriptor growth
and larger I/O requests.

- [ ] **Move the kernel out of conventional memory.** Add a second-stage
  BIOS loader that streams the kernel through a reusable low-memory buffer
  into E820-validated RAM above 1 MiB. Validate the full kernel extent,
  including `.bss` and the startup stack. Load the `boot:` FAT32 image as a
  separate module and hand both memory ranges to the kernel for reservation
  before allocator startup. Test a kernel larger than conventional memory
  and a destination that overlaps BIOS-reserved RAM in QEMU.
  [BIOS loader](BOOT.md#bios-loader) · [Boot checks](BUILD.md#boot-checks)
- [ ] **Grow the per-process descriptor table.** Today each process has 16
  slots, including stdin, stdout, and stderr. Let the table grow on demand
  up to a per-process limit while preserving existing descriptor numbers.
  [File I/O](FILEIO.md#descriptor-abi)
- [ ] **Allow larger reads and writes.** Each request currently tops out
  at 256 bytes. Transfer larger requests in bounded chunks, keeping terminal
  input line-oriented. [System calls](INTERRUPTS.md#system-calls)
- [ ] **Scale beyond eight worker slots.** Kernel workers and user threads
  share the fixed table, and the terminal worker occupies one slot. Revisit
  slot allocation and the scheduler's table scans as more processes run
  concurrently. [Threads](THREADS.md#startup-and-lifetime)
- [ ] **Support longer paths and FAT long filenames.** The path limit is
  127 bytes, and FAT32 lookup supports ASCII 8.3 components. A larger path
  limit allows deeper directory trees. Long filename support allows longer
  individual names. [File I/O](FILEIO.md#fat32-scope)
- [ ] **Revisit user stack and address-space sizing.** XNF now maps writable
  program data and grows a per-process heap for Newlib `malloc`. The process
  still has one 4 KiB stack page within one 4 MiB user window.
  [Address spaces](MEMORY.md#private-user-address-spaces) ·
  [Newlib probe](BUILD.md#optional-newlib-pe32-probe)

## Reading order

| Guide | Subject |
| --- | --- |
| [BOOT.md](BOOT.md) | From BIOS entry to C: CPU requirements, addresses, descriptors, stacks |
| [MEMORY.md](MEMORY.md) | Firmware memory maps, physical ownership, paging, virtual allocation |
| [HEAP.md](HEAP.md) | Aligned byte allocations, calloc, coalescing, and page reclamation |
| [HELPERS.md](HELPERS.md) | Managed strings and borrowed-pointer containers |
| [OBJECTS.md](OBJECTS.md) | Typed objects, named registry, and reference ownership |
| [IO.md](IO.md) | VGA cells, hardware cursor, port I/O, formatting API |
| [FILEIO.md](FILEIO.md) | Drive names, the embedded FAT32 volume, and file descriptors |
| [INTERRUPTS.md](INTERRUPTS.md) | Exceptions, normalized stack frames, PIC, timer, idle loop |
| [THREADS.md](THREADS.md) | Experimental kernel threads and context switches |
| [BUILD.md](BUILD.md) | Freestanding toolchain, disk-image pipeline, optional tests and validation |

[AGENTS.md](../AGENTS.md) holds repository editing and verification instructions.
The technical guides explain current behavior and limitations for any reader.

## Initialization order

1. The BIOS executes [kernel/boot/boot.asm](../kernel/boot/boot.asm) at physical `0x7C00`.
   The sector loads the kernel from the next disk sector to `0x10000` and
   far-jumps to `1000:0000`.
2. [kernel/boot/kernel.asm](../kernel/boot/kernel.asm) uses a temporary stack in the loaded image,
   checks the i686 CPU baseline, collects the BIOS E820 map, enables A20,
   installs a flat GDT, and enters 32-bit protected mode with IRQs disabled.
3. [kernel/boot/boot_memory.c](../kernel/boot/boot_memory.c) validates the entire kernel extent
   before assembly uses the final stack or clears `.bss`.
4. Assembly installs the exception/timer infrastructure and calls
   [kernel_main](../kernel/src/core/kernel.c).
5. C initializes the console and normalized memblock map, prepares and enables
   paging, initializes PMM, and permanently retires bootstrap allocation.
   A test build additionally runs the PMM ownership self-test.
6. VMM initializes its virtual arena, then the heap and object manager initialize
   without reserving backing pages. Boot configures the PS/2 keyboard before
   enabling interrupts. Normal boot mounts the embedded FAT32 volume as
   `boot:` and the synthetic `sys:` volume, starts the scheduler and
   terminal and clock workers, launches the
   `cmd.x` shell from the volume, and retires the bootstrap context. The
   kernel idles when no process is runnable. Test builds retain the bootstrap
   idle loop for fixtures.

The order is part of correctness: early C cannot use zero-initialized globals
before `.bss` is cleared, PMM needs the normalized reservations, and VMM needs
both paging and physical allocation. Boot enables maskable interrupts only
when the infrastructure and allocators are ready.

## Subsystem boundaries

| Sources | Responsibility |
| --- | --- |
| `kernel/boot/boot.asm`, `kernel/boot/kernel.asm` | BIOS loading and processor startup |
| `kernel/boot/boot_memory.c`, `kernel/src/mem/memory.c` | Early RAM validation and byte-granularity firmware map |
| `kernel/src/mem/pmm.c` | Physical frame ownership, independent of virtual addresses |
| `kernel/src/mem/paging.c`, `kernel/arch/i386/paging.asm` | Page-table mechanics and hardware activation |
| `kernel/src/mem/vmm.c` | Virtual range ownership and mappings backed by PMM frames |
| `kernel/src/mem/kheap.c` | Byte-sized object allocations inside VMM-backed extents |
| `kernel/src/core/helpers.c` | Managed strings, byte helpers, and borrowed-pointer containers |
| `kernel/src/core/object.c` | Typed object lifetime and named-object registry |
| `kernel/src/drivers/` | VGA, PS/2 keyboard, CMOS RTC, PIT-backed timekeeping, and RAM block device |
| `kernel/src/io/terminal.c` | Console line editing, echo, and completed-line reads |
| `kernel/src/io/file.c` | Object-backed open files and descriptor tables |
| `kernel/src/io/volume.c`, `kernel/src/io/fat32.c` | Named volumes and the read-only FAT32 backend |
| `kernel/src/io/system_volume.c` | Synthetic `sys:` namespace and clock snapshots |
| `kernel/arch/i386/interrupts.asm`, `kernel/arch/i386/interrupts.c` | Hardware entry/exit and exception diagnostics |
| `kernel/arch/i386/threads.asm`, `kernel/src/proc/scheduler.c` | Kernel thread entry, scheduling, and stack lifetime |
| `user/hello/hello.asm`, `tests/kernel/hello_image.asm` | Ring-3 hello fixture embedded in test kernels |
| `user/cmd/`, `user/saytime/` | Programs packaged on the boot volume |
| `user/runtime/`, `user/newlib/` | Common process startup, XNF libc hooks, and Newlib probe |
| `kernel/src/mem/address_space.c` | Private user address-space construction and teardown |
| `kernel/src/proc/process.c` | Process object ownership of address spaces and descriptor tables |
| `kernel/src/proc/executable.c`, `kernel/src/proc/syscall.c` | PE32 executable loading and user syscall dispatch |
| `kernel/src/core/kernel.c` | Initialization order, timer bookkeeping, and user program launch |
| `kernel/src/core/panic.c` | Fatal errors after the normal console becomes available |

Kernel headers live in `kernel/include/`. Shared syscall and type declarations
live in `include/`. `kernel/include/paging_internal.h` defines translation
operations. Virtual-slot and physical-frame ownership belong to the allocators.

## Current scope

The kernel runs on one CPU with a preemptive scheduler that can create workers
at runtime and reclaim their stacks when they return. The scheduler can also
start a built-in image via `start_process()` or load an executable from a
volume via `start_process_from_path()`. Core shared services
exclude preemption internally on that CPU. Virtual
addresses below `0x10000000` belong to the kernel. Private user directories
map program sections and the stack above that boundary. This boundary says
nothing about where the kernel's physical RAM must come from.

VMM can return zeroed, virtually contiguous allocations in units of 4 KiB.
The heap provides 16-byte-aligned `kmalloc`/`kcalloc` objects and `kfree`, returning
empty extents to VMM. User code can read and write through standard console
descriptors, read files from the embedded FAT32 volume, and exit through
system calls. Runtime I/O to the BIOS boot device remains future work.
The PIT generates timer IRQs
at approximately 100 Hz. Kernel section protection, guard pages, demand paging,
and SMP synchronization are future work, not implied by the existing paging.
