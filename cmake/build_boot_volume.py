"""Pack a deterministic FAT32 superfloppy as sparse 512-byte sector records."""

import re
import struct
import sys
from pathlib import Path


SECTOR = 512
CLUSTERS = 65525  # Minimum data cluster count that identifies FAT32.
RESERVED = 32
FAT_COPIES = 2
FAT_SECTORS = ((CLUSTERS + 2) * 4 + SECTOR - 1) // SECTOR
DATA_START = RESERVED + FAT_COPIES * FAT_SECTORS
TOTAL = DATA_START + CLUSTERS
EOC = 0x0FFFFFFF
SHORT_NAME = re.compile(r"[A-Za-z0-9!#$%&'()@^_`{}~\-]{1,8}(\.[A-Za-z0-9!#$%&'()@^_`{}~\-]{1,3})?")


def short_name(path):
    if not SHORT_NAME.fullmatch(path.name):
        raise ValueError(f'{path}: expected a FAT 8.3 name')
    base, _, extension = path.name.upper().partition('.')
    return f'{base:8}{extension:3}'.encode('ascii')


def entry(name, attributes, cluster, size=0):
    record = bytearray(32)
    record[:11] = name
    record[11] = attributes
    # Use 1980-01-01, FAT's first date, without taking times from the host.
    for offset in (16, 18, 24):
        struct.pack_into('<H', record, offset, 0x21)
    struct.pack_into('<H', record, 20, cluster >> 16)
    struct.pack_into('<HI', record, 26, cluster & 0xFFFF, size)
    return record


def boot_sector():
    boot = bytearray(SECTOR)
    boot[:11] = b'\xeb\x58\x90XNF     '
    struct.pack_into('<HBHB', boot, 11, SECTOR, 1, RESERVED, FAT_COPIES)
    boot[21] = 0xF8  # Fixed disk media descriptor, echoed in FAT entry zero.
    struct.pack_into('<HH', boot, 24, 63, 255)
    struct.pack_into('<IIIHHIHH', boot, 28, 0, TOTAL, FAT_SECTORS, 0, 0, 2, 1, 6)
    struct.pack_into('<BBBI', boot, 64, 0x80, 0, 0x29, 0x584e4601)
    boot[71:90] = b'NO NAME    FAT32   '
    boot[510:] = b'\x55\xaa'
    return boot


def build(source, extra_files=()):
    sectors = {}
    fat = [0x0FFFFFF8, EOC]

    def allocate(size):
        count = (size + SECTOR - 1) // SECTOR
        if not count:
            return 0
        first = len(fat)
        if first + count > CLUSTERS + 2:
            raise ValueError('boot volume is out of clusters')
        fat.extend(range(first + 1, first + count))
        fat.append(EOC)
        return first

    def store(cluster, contents):
        for offset in range(0, len(contents), SECTOR):
            number = DATA_START + cluster - 2 + offset // SECTOR
            sector = contents[offset:offset + SECTOR].ljust(SECTOR, b'\0')
            if any(sector):
                sectors[number] = sector

    def directory(path, parent, root=False):
        children = {}
        sources = list(path.iterdir())
        if root:
            sources.extend(extra_files)
        for child in sorted(sources):
            if child.is_symlink() or not (child.is_file() or child.is_dir()):
                raise ValueError(f'{child}: expected a regular file or directory')
            name = short_name(child)
            if name in children:
                raise ValueError(f'{child}: duplicate case-insensitive FAT name')
            children[name] = child

        count = len(children) + (0 if root else 2) + 1  # Include the end marker.
        cluster = allocate(count * 32)
        contents = bytearray()
        if not root:
            contents += entry(b'.          ', 0x10, cluster)
            contents += entry(b'..         ', 0x10, parent)
        for name, child in sorted(children.items()):
            if child.is_dir():
                contents += entry(name, 0x10, directory(child, 0 if root else cluster))
            else:
                data = child.read_bytes()
                first = allocate(len(data))
                store(first, data)
                contents += entry(name, 0x20, first, len(data))
        contents += bytes(32)
        store(cluster, contents)
        return cluster

    directory(source, 0, root=True)
    fat_bytes = struct.pack(f'<{len(fat)}I', *fat)
    for offset in range(0, len(fat_bytes), SECTOR):
        sector = fat_bytes[offset:offset + SECTOR].ljust(SECTOR, b'\0')
        for copy in range(FAT_COPIES):
            sectors[RESERVED + copy * FAT_SECTORS + offset // SECTOR] = sector

    info = bytearray(SECTOR)
    struct.pack_into('<I', info, 0, 0x41615252)
    available = CLUSTERS - (len(fat) - 2)
    struct.pack_into('<III', info, 484, 0x61417272, available,
                     len(fat) if available else 0xFFFFFFFF)
    struct.pack_into('<I', info, 508, 0xAA550000)
    sectors[0] = sectors[6] = boot_sector()
    sectors[1] = sectors[7] = info
    return struct.pack('<I', TOTAL) + b''.join(
        struct.pack('<I', number) + data for number, data in sorted(sectors.items()))


if __name__ == '__main__':
    try:
        Path(sys.argv[2]).write_bytes(build(Path(sys.argv[1]), map(Path, sys.argv[3:])))
    except (OSError, ValueError) as error:
        raise SystemExit(str(error)) from error
