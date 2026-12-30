"""Build the BIOS disk image from a bounded loader and two padded payloads."""
import argparse
from pathlib import Path
import struct
import subprocess


def align(value, boundary):
    return (value + boundary - 1) // boundary * boundary


def pad(data, size):
    if len(data) > size:
        raise ValueError('payload exceeds its reserved disk extent')
    return data.ljust(size, b'\0')


def build_image(boot, stage2, kernel, module, linked, nm, output):
    symbols = {}
    for line in subprocess.check_output([nm, '-n', linked], text=True).splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] in ('__kernel_start', '__kernel_end'):
            symbols[parts[2]] = int(parts[0], 16)
    base = symbols['__kernel_start']
    end = max(symbols['__kernel_end'], align(base + len(kernel), 4096))
    if base != 0x100000 or end >= 0x10000000 or not kernel or not module:
        raise ValueError('invalid kernel extent or empty boot payload')

    # Stage 1 reads sectors 1..16. The last is a manifest at physical 0x9e00.
    # LBAs are 64-bit and byte sizes exclude disk padding.
    kernel_lba = 17
    module_lba = kernel_lba + align(len(kernel), 512) // 512
    if end + align(len(module), 4096) >= 1 << 32:
        raise ValueError('module exceeds the loader address space')
    manifest = struct.pack('<IIQIIQI', 0x31464e58, base, kernel_lba, len(kernel),
                           end, module_lba, len(module))
    if len(boot) != 512:
        raise ValueError('the BIOS boot sector must be exactly 512 bytes')
    image = (boot + pad(stage2, 15 * 512) + pad(manifest, 512)
             + pad(kernel, align(len(kernel), 512)) + pad(module, align(len(module), 512)))
    Path(output).write_bytes(image)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ('boot', 'stage2', 'kernel', 'module', 'linked', 'nm', 'output'):
        parser.add_argument(field)
    args = parser.parse_args()
    build_image(*(Path(getattr(args, field)).read_bytes()
                  for field in ('boot', 'stage2', 'kernel', 'module')),
                args.linked, args.nm, args.output)
