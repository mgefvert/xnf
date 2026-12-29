# Building and validating XNF

The build creates a raw BIOS disk image, not a host executable to run directly.
See the [overview](OVERVIEW.md) for architecture and [boot guide](BOOT.md)
for the loader and linker assumptions that the build must preserve.

## Tools and configurations

CMake uses NASM, CLion's MinGW GCC/binutils, Python 3, and QEMU `qemu-system-i386`.
NASM emits a 32-bit COFF object for the kernel entry and a flat binary for the
boot sector. MinGW GCC defaults to a 64-bit target, so the actual C commands
explicitly request `-m32 -march=i686`. There are no linked C runtime objects
or standard libraries.

The normal configuration is `cmake-build-debug`. Build it with the configured
CLion toolchain or the same tools from a shell:

```text
cmake --build cmake-build-debug
```

CMake caches absolute source and build paths. After moving a checkout, create
fresh build directories and configure them for the new location; reusing a
copied cache can point commands at the old checkout.

The `kernel_c_model` object target is excluded from the real image build. It
lets CLion understand the C files and headers; custom compile commands build
the real objects. Both use the same flags. Among those flags:

| Flag | Reason |
| --- | --- |
| `-m32 -march=i686` | Match the assembly, ABI, and checked CPU minimum |
| `-mno-sse -mno-mmx` | Startup does not initialize SIMD execution state |
| `-ffreestanding -fno-builtin` | Compile for a kernel without assuming hosted library services |
| `-fno-pie` | Use the fixed addresses expected by the flat image |
| `-fno-stack-protector` | Avoid runtime guard symbols and failure handlers |
| `-fno-asynchronous-unwind-tables -fno-unwind-tables` | No stack-unwinding runtime exists |
| `-Wall -Wextra -Werror` | Treat compiler diagnostics as build failures |

The real link passes the kernel assembly object, the boot volume object,
and selected kernel C objects. Test images also link the hello fixture and ring-3 probes from
`tests/kernel/user_preempt.asm` and `tests/kernel/user_syscalls.asm`.
Register new kernel C sources in `KERNEL_C_SOURCES` in `CMakeLists.txt`.
The list fixes link order, and generated objects mirror the source tree under
`objects/`. CMake discovers headers under `kernel/include/` and `include/`.
Optional C tests live under `tests/kernel/` and are included only when
`XNF_BUILD_TESTS=ON`. Those test sources use `-Os` to leave room in the
conventional-memory footprint. Kernel sources retain the normal flags. The CLion
code model uses the same per-source flags. Test functions stay outside normal
allocator headers.

## Image pipeline

1. Assemble `kernel/boot/kernel.asm` with NASM `-f win32`. It includes
   `paging.asm`, `interrupts.asm`, and `threads.asm` from `kernel/arch/i386/`
   after switching to `BITS 32`. All three are explicit build dependencies.
2. Compile the freestanding C files, build the user image described below, and
   link with `kernel/boot/kernel.ld`. The `.boot` section comes first and keeps the real-mode
   entry and temporary stack in the initial 64 KiB segment.
3. MinGW's PE-oriented linker produces an intermediate `kernel_linked.exe`
   whose section addresses match physical placement. It is a symbol source
   for tests, not a Windows program to launch.
4. `objcopy --change-addresses -0x10000 -O binary` produces `kernel.bin`.
   This arranges flat-file offsets; it does not change already-linked symbol
   references inside the code. `.bss` and the final stack consume RAM, not
   bytes in this flat file.
5. `cmake/PrepareKernel.cmake` rounds the file size upward to 512-byte sectors,
   checks that the padded load fits below `0xA0000`, and produces
   `kernel.padded.bin` and `kernel_sectors.inc`. NASM generates any required
   zero padding.
6. Assemble `kernel/boot/boot.asm` with the generated include. The loader uses the total
   sector count to issue successive BIOS reads of up to 64 sectors.
7. `cmake/CreateDiskImage.cmake` checks sizes and concatenates the 512-byte
   boot sector and padded kernel into `xnf.img`: boot is LBA 0, kernel LBA 1.

Generated objects, temporary padding files, binaries, includes, and disk images
belong in the build directory. The source tree holds source and build scripts.

### Embedded boot volume

The build runs `cmake/build_boot_volume.py` on [disks/boot](../disks/boot)
to generate `boot_volume.bin` in the build directory. NASM embeds its sparse
sectors in the kernel's read-only data. Editing, adding, or removing files
rebuilds the payload. The build also links [user/cmd/cmd.c](../user/cmd/cmd.c) and
its assembly entry point as `cmd.x` with the MinGW PE32 linker, then adds
that generated executable to the volume root. See [file I/O](FILEIO.md)
for the loader and shell.

### Test-only hello fixture

NASM assembles [user/hello/hello.asm](../user/hello/hello.asm) separately. The user linker
script places its entry at `0x10000000`, the start of the reserved user virtual
range. Objcopy extracts the single read-only segment as `user_hello.bin`.
[tests/kernel/hello_image.asm](../tests/kernel/hello_image.asm) embeds those
bytes in the test kernel's read-only data. Normal builds launch the shell
from `boot:`.

The [ProcessImage descriptor](../kernel/include/process_image.h) gives the process loader
the user entry address, the segment's user address, and its kernel source
pointer and exact byte count. The address-space loader copies the image to
private user text pages and supplies a stack. `start_process()` sets up a
ring-3 context on that address space.

The sample uses the `int 0x80` ABI. EAX holds the call number.
Write (1) and read (3) take a descriptor in EBX, buffer address in ECX, and
byte count in EDX. Process exit (2) takes the status in EBX. See
[system calls](INTERRUPTS.md#system-calls).

### Optional Newlib PE32 probe

The probe links a subset of unmodified Newlib `4.5.0.20241231` sources
with the same MinGW COFF compiler and PE32 linker used for `cmd.x`. The
archive includes the single-threaded nano allocator, buffered file input,
and Newlib's reentrant syscall wrappers. The XNF hooks translate errors
to Newlib `errno` values and split large writes into syscall-sized chunks.
The boot volume supports read-only stream modes.

Download the [official release archive](https://sourceware.org/pub/newlib/newlib-4.5.0.20241231.tar.gz)
and configure a separate build with the same toolchain and generator as
`cmake-build-tests`.

```text
cmake -S . -B cmake-build-newlib -DXNF_BUILD_TESTS=ON -DXNF_NEWLIB_ARCHIVE=/absolute/path/to/newlib-4.5.0.20241231.tar.gz
cmake --build cmake-build-newlib
python tests/newlib_qemu.py --build cmake-build-newlib
```

The build verifies the archive digest, stages the upstream sources and
`COPYING.NEWLIB` under `newlib-probe/`, and adds the generated `newlib.x` to
the boot volume. The QEMU test checks the link map for the allocator and
stdio routines, loads `boot:\newlib.x` through the regular executable loader,
and verifies heap growth, shrinking, reuse, allocation failure, `fopen`,
`fread`, `fseek`, `fclose`, EOF, `ENOENT`, and cleanup at 128 and 512 MiB.

Set `XNF_NEWLIB_ARCHIVE` in the normal build to add `boot:\saytime.x`
to the image launched by the `run` target. Use the same archive as above.

```text
cmake -S . -B cmake-build-debug -DXNF_NEWLIB_ARCHIVE=/absolute/path/to/newlib-4.5.0.20241231.tar.gz
cmake --build cmake-build-debug
python tests/saytime_qemu.py --build cmake-build-debug
```

At the `boot:\>` prompt, type `saytime.x`. The program uses Newlib
`time()` and `gmtime_r()` and prints a UTC date. The fixed-clock QEMU
test checks a leap day after 2038, verifies exit comes before the next
prompt, and checks resource cleanup across repeated launches.

## Running

The `run` target launches QEMU against the freshly built image:

```text
cmake --build cmake-build-debug --target run
```

Equivalently, launch QEMU with `-drive format=raw,file=PATH_TO_BUILD/xnf.img`.
The normal image should report memory initialization and paging success, reach
`Kernel started.`, and prompt with `boot:\>`. Try `lsvol`, `cat readme.txt`,
or `cat sys:/clock/rtc`. XNF assumes the BIOS VGA
text mode; see [I/O](IO.md) and
[interrupts](INTERRUPTS.md).
Full E820 and memblock maps and paging layout diagnostics are printed
by test builds.

## Validation

The test build includes ownership self-tests and host-selectable test/fault
entry points, and keeps the scheduler inactive on ordinary boot so fixtures
can use the full allocator state. Test scripts
discover addresses from linked symbols and CR3 rather than fixed physical
locations. The following commands and coverage describe the supported checks.

Normal builds exclude self-tests and deliberate fault probes. Configure a
separate test build with the normal build's compiler/generator, then run:

```text
cmake -S . -B cmake-build-tests -DXNF_BUILD_TESTS=ON
cmake --build cmake-build-tests
python tests/boot_qemu.py --build cmake-build-debug
python tests/boot_qemu.py --build cmake-build-tests
python tests/cmd_qemu.py --build cmake-build-debug
python tests/clock_qemu.py --build cmake-build-debug
python tests/hello_qemu.py --build cmake-build-tests
python tests/fileio_qemu.py --build cmake-build-tests
python tests/pmm_qemu.py --build cmake-build-tests
python tests/vmm_qemu.py --build cmake-build-tests
python tests/kheap_qemu.py --build cmake-build-tests
python tests/helpers_qemu.py --build cmake-build-tests
python tests/object_qemu.py --build cmake-build-tests
python tests/scheduler_qemu.py --build cmake-build-tests
```

Shared infrastructure lives in `tests/qemu_test.py`, with no argument parsing
or process execution at import. C test sources live in `tests/kernel/` and
are included only with `XNF_BUILD_TESTS=ON`; their declarations live in
`kernel/include/kernel_test.h`, outside the public allocator interfaces.

Helper tests use the heap harness in disposable guests to exercise strings,
containers, pressure rollback, and ownership cleanup. See
[HELPERS.md](HELPERS.md) for their contracts.

Object-manager tests use the same heap harness, plus isolated pre-heap and
invalid-release guests. See [OBJECTS.md](OBJECTS.md).

Scheduler tests use disposable guests for explicit and timer-driven switches,
runtime creation, repeated stack reclamation, wait-queue wakeups, and ring-3
preemption with return to user code. They also verify invalid syscall
arguments and descriptor permissions. Process cleanup tests cover two live
processes, normal exit, user faults, and partial startup failure, checking
that heap and page ownership return to baseline.
The shell checks use the normal image and inject PS/2 keys to exercise
directory enumeration, file reads, directory changes, and exit. The clock
test starts QEMU with a fixed RTC and exercises drive switching and
both clock files. The hello
checks use the test build and inject PS/2 keys after observing the greeting process on the
terminal wait queue. They verify echoed edits while the read stays blocked
and a greeting after Enter. Test builds also confirm that a complete line
can be queued before launching the reader. Both cases check the greeting,
process exit, and continued timer progress with no further console output.
See [THREADS.md](THREADS.md).

### Boot checks

The boot suite requires GDB. It builds a separate disk with at least 197 kernel
sectors, compares every padded byte in RAM at the kernel entry breakpoint, and
verifies that initialization and timer ticks follow. It also checks ordinary
128/512 MiB boots, rejection
of 486/Pentium CPUs, the real legacy-response normalization branch, and
disabled reservations. Rejected reserved `.bss`/stack, gapped, disabled-RAM,
and overflowing layouts must leave sentinel bytes throughout `.bss` and the
final stack unchanged and remain halted without exceptions or resets.

### PMM checks

The PMM suite checks every physical bitmap bit against an independent E820
model, 128/512 MiB boots, timers, faults/resets, overlapping/disjoint/partial
regions, disabled entries, the top frame below 4 GiB, and bootstrap retirement.
The top-frame fixture has exactly three allocatable frames, compared as a
set; tests do not depend on allocation order. PMM tests never dereference
frames. Synthetic E820 and retirement cases require GDB; use `--gdb PATH` if discovery fails.

### VMM checks

The VMM suite requires GDB. It redirects disposable, normally booted guests
to explicit test entry points, so ordinary startup does not run exhaustive
tests. Real 128/512 MiB guests cover zeroing, data independence, page/table
boundaries, virtual reuse, noncontiguous physical frames, high physical RAM,
borrowed mappings, TLB remapping, permissions, invalid operations, physical
exhaustion with partial rollback, virtual exhaustion/fragmentation, and IF
preservation. A separate fixture exposes only high allocatable frames in real
512 MiB RAM, with a reserved hole guaranteeing noncontiguous backing. The
ordinary 512 MiB guest checks timer delivery during a large allocation.
Host checks compare the full PMM and VMM bitmaps before/after,
verify every kernel PTE and all future-user PDEs, and confirm timer progress.
Separate guests verify exact fault addresses/error codes and halted IRQ state
for null, freed, read-only-write, and bootstrap user-boundary accesses. The
process fixture tests two private CR3s at the same user addresses, user and
supervisor page permissions, shared kernel mappings, and rollback under
physical exhaustion. Two further guests require page faults on a write to
the process text and a write to its unmapped stack guard. Logs and
snapshots stay in the build directory. VMM write fixtures describe only RAM
actually backed by the emulator; PMM-only fixtures may describe synthetic RAM.

### Heap checks

`tests/kheap_qemu.py` requires GDB and runs guest-side tests from
`tests/kernel/kheap_test.c`. Normal 128/512 MiB guests and a high-memory,
physically fragmented fixture cover alignment, non-overlap, boundary sizes,
data independence, block splitting/coalescing, dirty-block and multi-page
calloc, multiplication/alignment/page-rounding overflow, and mixed allocation
orders. A separate VMM reservation forces nonadjacent heap extents.

Physical/virtual exhaustion must preserve live payloads and leave failed
growth without ownership leaks. Existing free blocks must still work without
new pages, and minimal growth must use a final available page when four-page
growth fails. Releasing pressure must allow allocation to recover. Full PMM
and VMM bitmaps, page tables, counters, and the empty extent list are checked
after positive tests, with continued timer progress and preserved IF.

A preinitialization guest checks null allocation/no-op null free before heap
startup. Disposable negative guests verify aligned/unaligned interior frees,
double frees both inside live extents and after unmapping, foreign VMM and
unmapped addresses, and repeated/out-of-order initialization. These must panic
and remain halted with IRQs disabled and stable ownership. A final guest writes
through a released extent pointer and must fault at that address with the
expected non-present supervisor-write error code. See [HEAP.md](HEAP.md)
for the supported API and execution model.
