# XNF volumes and files

Normal boot mounts the embedded FAT32 volume as **boot:** before starting the
scheduler. The volume supplies read-only system data from [disks/boot](../disks/boot).
The build currently ships `readme.txt`. The BIOS still loads the kernel from
its boot device. At runtime, `boot:` reads the kernel-resident payload.

## Drive names and ownership

A file path has the form `boot:\readme.txt` or `boot:\docs\readme.txt`.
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

Errors are negative. Open reports `-2` for a missing file, `-5` for invalid
filesystem data encountered during lookup, `-12` for exhausted object
resources, `-14` for an inaccessible path buffer, `-19` for an unknown drive,
`-22` for an invalid path or length, and `-24` when the descriptor table is
full. Read and close report `-9` for invalid descriptors. Write also reports
`-9` when given a read-only descriptor. Process exit closes every remaining
descriptor. [Console descriptor I/O](IO.md#standard-descriptors) uses the same
table and retains its terminal behavior.

## FAT32 scope

The reader supports regular files, subdirectory traversal, and case-insensitive
ASCII 8.3 components. It checks the active FAT, cluster ranges, and chain
lengths, and reads only up to the file size. Absolute paths use backslashes.
Long file names, directory listing, writes, and relative paths are future work.

The [image builder](../cmake/build_boot_volume.py) emits a little-endian
logical sector count followed by sorted records consisting of a 32-bit LBA
and a 512-byte sector. Omitted logical sectors read as zero. This fits a
valid FAT32 geometry in the conventional-memory BIOS load window. The builder
rejects filenames outside the supported 8.3 subset and case-folded name
collisions.

`python tests/fileio_qemu.py --build cmake-build-tests` checks the embedded
file from ring 3 at 128 and 512 MiB. The suite also mounts a separate RAM
fixture to check subdirectories, fragmented reads, and corrupt-chain rejection.
It checks that unmount preserves existing opens and that close and process exit
release descriptor and volume references.
