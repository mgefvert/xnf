# XNF boot and processor setup

XNF boots on a legacy BIOS and enters the i686 kernel at physical 1 MiB.
The [build guide](BUILD.md#image-pipeline) describes the disk image.

## BIOS loader

[Stage 1](../kernel/boot/boot.asm) is a 512-byte BIOS sector at physical
`0x7C00`. It saves the boot drive from `DL`, checks INT `13h` extensions, and
reads 16 sectors starting at LBA 1. The destination is physical
`[0x8000, 0xA000)`, with the last sector reserved for the build-generated
manifest. Stage 1 passes `DL` through to [stage 2](../kernel/boot/stage2.asm).
Both stages use a stack that grows down from `0x7C00`. A disk failure prints
a red `E` in VGA text memory and halts.

Stage 2 tests for CPUID and rejects CPU families below 6 before calling
i686 C code. It collects the BIOS E820 map and enables the fast A20 gate at
port `0x92`. Its A20 probe toggles a loader-owned low byte and checks for
an alias one MiB above it, restoring the original byte.

The manifest gives the exact payload byte sizes, 64-bit starting LBAs,
the kernel load base and the full page-aligned kernel end. The kernel
extent includes `.bss`, alignment and the 16 KiB startup stack. The FAT32
module starts at that end and occupies separate frames. Before copying
either payload, stage 2 validates coverage of both complete extents,
including the module's final partial page.

Stage 2 reads at most 64 sectors per INT `13h` call into a reusable 32 KiB
buffer at physical `0x10000`. It enters protected mode with interrupts
disabled to copy the exact payload bytes, then returns to real mode for
the next BIOS call. The buffer stays within a single 64 KiB DMA window.
The final module frame is zero-filled after the last payload byte.

## BIOS memory discovery

INT `15h`, function E820, receives the `SMAP` signature and an opaque
continuation token in `EBX`. Zero starts the query, and a returned zero
ends it. Stage 2 holds up to 32 records and marks incomplete discovery as
a failure. Each record contains a 64-bit base, 64-bit length, 32-bit type
and 32-bit attributes. Legacy 20-byte responses get enabled attributes
of `1`. Extended records with attribute bit 0 clear are ignored.

The shared validator checks address arithmetic and rejects enabled
non-RAM overlaps. It extends usable coverage through adjacent or
overlapping records in any order and rejects gaps. Failure writes
a diagnostic using raw VGA stores and halts with interrupts disabled.
The kernel later normalizes the map for [physical ownership](MEMORY.md).

## Protected-mode handoff

Stage 2 jumps to the flat kernel entry with paging and interrupts disabled,
a valid low stack, and `ESI` pointing to the versioned
[boot info](../kernel/include/boot_info.h). Boot info holds the E820 records
and the physical base and exact byte count of the FAT32 module.

[Kernel entry](../kernel/boot/kernel.asm) loads its own GDT and calls
`boot_memory_check()` on the loader stack. The check validates the handoff
and both destinations again and copies the data into kernel-owned
storage that survives zeroing. Assembly then switches to the kernel
stack and clears exactly `[__bss_start, __bss_end)`. By PMM initialization
the low stack, loader, manifest, and bounce buffer are dead. Complete
E820-usable frames in those ranges enter the normal free pool. Page zero
and firmware reservations remain reserved.

## Linker layout and C interface

[The kernel linker script](../kernel/boot/kernel.ld) places `__kernel_start`
at `0x100000`. The image begins with the 32-bit `.boot` entry, followed by
`.text`, `.rodata`, and `.data`. The `NOLOAD` sections `.bss` and `.stack`
consume RAM. The exclusive `__kernel_end` includes both sections and
any alignment padding. The linked kernel must leave room below
the kernel/user virtual boundary at `0x10000000`.

Assembly uses 32-bit cdecl for C calls and clears the direction flag before
entry. EAX/ECX/EDX are caller-saved. EBX/ESI/EDI/EBP are callee-saved.
MinGW prefixes C symbol names with an underscore.

The runtime GDT uses ring-0 selectors `0x08` and `0x10` and ring-3 selectors
`0x1B` and `0x23`. The TSS at selector `0x28` supplies `SS0:ESP0` for entry
from user mode. Its I/O bitmap lies outside its limit, so user code with
IOPL zero has no direct port access. Assembly initializes interrupts
and calls `kernel_main()`. See the [initialization order](OVERVIEW.md#initialization-order).
