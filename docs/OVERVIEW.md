# XNF kernel overview

XNF is a small educational 32-bit x86 kernel. It boots through a legacy BIOS,
enters protected mode, establishes paging and memory allocators, then runs
an interactive ring-3 greeting program. It is
freestanding: there is no host OS, C runtime startup, or standard library to
initialize globals, allocate memory, or print messages on its behalf.

## Things to do

Use this list when reviewing the **State of the Kernel**. Report which limits
still apply and which ones have been lifted. Start with descriptor growth
and larger I/O requests. Give processes writable data and a heap before
bringing up larger utilities.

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
- [ ] **Expand writable user memory.** The loader uses one 4 MiB user
  address window and maps one 4 KiB writable stack page alongside read-only
  program text. Add writable program data and a user heap, then revisit
  stack sizing and the address-space layout. [Address spaces](../src/address_space.c)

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

1. The BIOS executes [asm/boot.asm](../asm/boot.asm) at physical `0x7C00`.
   The sector loads the kernel from the next disk sector to `0x10000` and
   far-jumps to `1000:0000`.
2. [asm/kernel.asm](../asm/kernel.asm) uses a temporary stack in the loaded image,
   checks the i686 CPU baseline, collects the BIOS E820 map, enables A20,
   installs a flat GDT, and enters 32-bit protected mode with IRQs disabled.
3. [src/boot_memory.c](../src/boot_memory.c) validates the entire kernel extent
   before assembly uses the final stack or clears `.bss`.
4. Assembly installs the exception/timer infrastructure and calls
   [kernel_main](../src/kernel.c).
5. C initializes the console and normalized memblock map, prepares and enables
   paging, initializes PMM, and permanently retires bootstrap allocation.
   A test build additionally runs the PMM ownership self-test.
6. VMM initializes its virtual arena, then the heap and object manager initialize
   without reserving backing pages. Boot configures the PS/2 keyboard before
   enabling interrupts. Normal boot mounts the embedded FAT32 volume as
   `boot:`, starts the scheduler and terminal worker, launches the
   built-in `hello` process, and retires the bootstrap context. The process
   prompts for a name, prints a greeting after Enter, and exits. The kernel
   idles when no process is runnable. Test builds retain the bootstrap idle
   loop for fixtures.

The order is part of correctness: early C cannot use zero-initialized globals
before `.bss` is cleared, PMM needs the normalized reservations, and VMM needs
both paging and physical allocation. Boot enables maskable interrupts only
when the infrastructure and allocators are ready.

## Subsystem boundaries

| Sources | Responsibility |
| --- | --- |
| `asm/boot.asm`, `asm/kernel.asm` | BIOS loading and processor startup |
| `src/boot_memory.c`, `src/memory.c` | Early RAM validation and byte-granularity firmware map |
| `src/pmm.c` | Physical frame ownership, independent of virtual addresses |
| `src/paging.c`, `asm/paging.asm` | Page-table mechanics and hardware activation |
| `src/vmm.c` | Virtual range ownership and mappings backed by PMM frames |
| `src/kheap.c` | Byte-sized object allocations inside VMM-backed extents |
| `src/helpers.c` | Managed strings, byte helpers, and borrowed-pointer containers |
| `src/object.c` | Typed object lifetime and named-object registry |
| `src/conio.c` | Text output, formatting, and cursor/color state |
| `src/keyboard.c` | PS/2 IRQ input, scancode buffering, and blocking reads |
| `src/terminal.c` | Console line editing, echo, and completed-line reads |
| `src/file.c` | Object-backed open files and descriptor tables |
| `src/fileio/` | Named volumes, embedded RAM disk, and read-only FAT32 |
| `asm/interrupts.asm`, `src/interrupts.c` | Hardware entry/exit and exception diagnostics |
| `asm/threads.asm`, `src/scheduler.c` | Kernel thread entry, scheduling, and stack lifetime |
| `user/hello.asm`, `asm/builtin_program.asm` | Separately linked user program embedded in the kernel image |
| `src/address_space.c` | Private user address-space construction and teardown |
| `src/process.c` | Process object ownership of address spaces and descriptor tables |
| `src/kernel.c` | Initialization order, timer bookkeeping, and user program launch |
| `src/panic.c` | Fatal errors after the normal console becomes available |

Public C interfaces live in `inc/`. `paging_internal.h` is deliberately an
implementation interface: installing a translation does not establish
ownership of either the virtual slot or the physical frame.

## Current scope

The kernel runs on one CPU with a preemptive scheduler that can create workers
at runtime and reclaim their stacks when they return. The scheduler can also
run a built-in image in ring 3 via `start_process()`. Core shared services
exclude preemption internally on that CPU. Virtual
addresses below `0x10000000` belong to the kernel. Private user directories
can map the built-in image and stack above that boundary. This boundary says
nothing about where the kernel's physical RAM must come from.

VMM can return zeroed, virtually contiguous allocations in units of 4 KiB.
The heap provides 16-byte-aligned `kmalloc`/`kcalloc` objects and `kfree`, returning
empty extents to VMM. User code can read and write through standard console
descriptors, read files from the embedded FAT32 volume, and exit through
system calls. Runtime I/O to the BIOS boot device remains future work.
The PIT generates timer IRQs
at approximately 100 Hz. Kernel section protection, guard pages, demand paging,
and SMP synchronization are future work, not implied by the existing paging.
