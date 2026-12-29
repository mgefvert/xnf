# XNF volumes and files

Normal boot mounts the embedded FAT32 volume as **boot:** and the synthetic
device namespace as **sys:** before starting the scheduler. The FAT32 volume
supplies read-only system data from [disks/boot](../disks/boot).
The build ships `readme.txt` and the [command shell](#xnf-executables). The BIOS still loads the kernel from
its boot device. At runtime, `boot:` reads the kernel-resident payload.

## Drive names and ownership

A file path has the form `boot:\readme.txt` or `sys:/clock/rtc`.
Both slash styles are accepted. A drive followed by a colon alone names its root.
Drive names allow ASCII letters, digits, underscores, and hyphens. The volume
layer lowercases the drive name and looks up a typed object under
`/volume/<drive>` in the [Object Manager](OBJECTS.md). FAT32 and the volume
layer each handle case folding for their own part of the path.

Mount validates the sparse RAM disk and FAT32 geometry before publishing the
name. A duplicate mount fails. A regular open takes a volume reference and
keeps its own file offset. Unmount removes the name. Open files continue to
use the same immutable backing until they close. The caller supplying a
payload must keep it alive through that point. The embedded payload lives
for the life of the kernel.

## Descriptor ABI

Each process starts with stdin, stdout, and stderr and has 16 descriptor slots.
Calls use `int 0x80`, the call number in EAX, and the result in EAX.

| Call | Arguments and result |
| --- | --- |
| `open` (4) | EBX points to the path bytes and ECX gives their length (1–127, without a terminator). Returns the lowest free descriptor. |
| `read` (3) | EBX is the descriptor, ECX points to the buffer, and EDX is the byte capacity (0–256). Returns bytes read, or zero at regular-file EOF. |
| `close` (5) | EBX is the descriptor. Returns zero and frees the slot for reuse. |
| `opendir` (6) | Takes the same path arguments as `open` and returns a directory descriptor. |
| `readdir` (7) | EBX is the directory descriptor and ECX points to a writable `XnfDirEntry`. Returns 1 for an entry and 0 at end. |
| `fstat` (9) | EBX is the descriptor and ECX points to a writable `XnfFileStat`. Returns zero and reports the descriptor's kind and byte size. |
| `seek` (10) | EBX is the descriptor, ECX is a signed offset, and EDX selects start (0), current position (1), or end (2). Returns the new signed 32-bit position. |
| `readvol` (13) | EBX is the zero-based index and ECX points to a writable `XnfVolumeEntry`. Returns 1 for a lowercase, NUL-terminated drive name and 0 at end. |

Use `close` for both types of descriptor. Directory entries contain a
null-terminated lowercase short name in a 13-byte array and a one-byte
directory flag. The iterator skips deleted records, volume labels, long-name
records, and FAT's dot entries.
Seeking applies to regular files. A read at or beyond EOF returns zero.

Errors are negative. Open reports `-2` for a missing file, `-5` for invalid
filesystem data encountered during lookup, `-12` for exhausted object
resources, `-14` for an inaccessible path buffer, `-19` for an unknown drive,
`-22` for an invalid path or length, and `-24` when the descriptor table is
full. Read and close report `-9` for invalid descriptors. Write also reports
`-9` when given a read-only descriptor. Process exit closes every remaining
descriptor. [Console descriptor I/O](IO.md#standard-descriptors) uses the same
table and retains its terminal behavior.

## System volume

`sys:/` lists the `clock` directory, which contains two read-only files.
`sys:/clock/rtc` returns the validated CMOS calendar as `YYYY-MM-DD HH:MM:SS UTC`.
`sys:/clock/usec` returns the maintained UTC clock as decimal microseconds
since 1970. Each successful open captures one newline-terminated snapshot.
Short reads and seeks use that snapshot. Opening the file again takes a
fresh sample. An unavailable clock returns `-5`. See [I/O](IO.md#real-time-clock).

From the shell, use `lsvol` to list mounted drives, `cd sys:` to switch to
the system root, and `cd clock` to explore its files. `cat sys:/clock/rtc`
works from any current drive. `cd boot:` returns to the boot volume.

## FAT32 scope

The reader supports regular files, subdirectory traversal, and case-insensitive
ASCII 8.3 components. It checks the active FAT, cluster ranges, and chain
lengths, and reads only up to the file size.
Long file names and writes are future work. The shell resolves relative
paths against its own current directory before invoking the kernel.

The [image builder](../cmake/build_boot_volume.py) emits a little-endian
logical sector count followed by sorted records consisting of a 32-bit LBA
and a 512-byte sector. Omitted logical sectors read as zero. This fits a
valid FAT32 geometry in the conventional-memory BIOS load window. The builder
rejects filenames outside the supported 8.3 subset and case-folded name
collisions.

## XNF executables

Normal boot starts `boot:\cmd.x` through `start_process_from_path()`. XNF
`.x` binaries use fixed-base i386 PE32 as a container and XNF's `int 0x80`
ABI at runtime. The loader stages a bounded file, checks header and section
ranges, requires a valid entry in an executable section, and copies the
sections into the new process's address space. Supported images use base
`0x10000000`, 4 KiB section alignment, and empty PE data directories.
The loader applies page write permissions. Non-PAE paging provides no NX bit.
Failed loads release the staging buffer and file reference.

The shell starts at `boot:\`. Built-in commands are `ls [directory]`,
`cat file`, `cd [directory]`, and `exit`. The shell accepts forward or
backslashes and resolves `.` and `..` within the boot drive.
A `.x` command resolves relative to the current directory or takes an
absolute path. The shell waits for that child before printing its next
prompt. The child gets standard terminal descriptors. The command takes
the executable path alone.

`python tests/fileio_qemu.py --build cmake-build-tests` checks the embedded
file from ring 3 at 128 and 512 MiB. The suite also mounts a separate RAM
fixture to check subdirectories, fragmented reads, corrupt-chain rejection,
and malformed executable rejection without resource leaks.
It checks that unmount preserves existing opens and that close and process exit
release descriptor and volume references.
`python tests/cmd_qemu.py --build cmake-build-debug` boots the shell and
exercises its commands through PS/2 input.
