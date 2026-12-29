"""Validate chunked loading and pre-.bss safety: python tests/boot_qemu.py --build cmake-build-debug.

GDB is required for the loader byte check and early E820 fixtures.
Run against both ordinary and XNF_BUILD_TESTS builds. Artifacts stay in build.
"""
import re
from pathlib import Path
import socket
import struct
import subprocess
import sys
import time

sys.dont_write_bytecode = True
from qemu_test import configure, HIDDEN


def make_large_image():
    source = Path(__file__).resolve().parents[1]
    fixture_dir = build / 'boot-multichunk'
    fixture_dir.mkdir(exist_ok=True)
    kernel = fixture_dir / 'kernel.bin'
    padded = fixture_dir / 'kernel.padded.bin'
    sector_include = fixture_dir / 'kernel_sectors.inc'
    boot = fixture_dir / 'boot.bin'
    image = fixture_dir / 'xnf.img'
    payload = (build / 'kernel.bin').read_bytes()

    # Force four reads, including a short final read with sector padding.
    # Vary the pattern by sector and byte so an incorrect LBA or destination
    # cannot appear correct. These extra bytes are checked before kernel entry.
    minimum_bytes = 197 * 512 - 19
    payload += bytes((offset // 512 * 31 + offset) & 0xff
                     for offset in range(len(payload), minimum_bytes))
    kernel.write_bytes(payload)
    cmake = environment.cache['CMAKE_COMMAND']
    nasm = environment.cache['NASM_EXECUTABLE']
    subprocess.run([cmake, f'-DKERNEL_INPUT={kernel}', f'-DKERNEL_PADDED={padded}',
                    f'-DKERNEL_INCLUDE={sector_include}', f'-DNASM_EXECUTABLE={nasm}',
                    '-P', str(source / 'cmake/PrepareKernel.cmake')],
                   cwd=fixture_dir, check=True)
    subprocess.run([nasm, '-f', 'bin', '-o', str(boot), str(source / 'kernel/boot/boot.asm')],
                   cwd=fixture_dir, check=True)
    subprocess.run([cmake, f'-DBOOT_BIN={boot}', f'-DKERNEL_PADDED={padded}', f'-DDISK_IMAGE={image}',
                    '-P', str(source / 'cmake/CreateDiskImage.cmake')],
                   cwd=fixture_dir, check=True)
    return image, padded.read_bytes()


def run_case(name, ram=128, cpu=None, fixture=None, reject=False, legacy=False,
             disk_image=None, expected_kernel=None):
    port = None
    if fixture is not None or legacy or expected_kernel is not None:
        with socket.socket() as endpoint:
            endpoint.bind(('127.0.0.1', 0))
            port = endpoint.getsockname()[1]
    guest = environment.guest(name, ram, port, cpu, disk_image=disk_image)
    try:
        if port:
            lines = ['set pagination off', 'set confirm off', 'set architecture i386',
                     f'target remote 127.0.0.1:{port}']
            if expected_kernel is not None:
                # Snapshot at the loader's far jump, before real-mode setup
                # can modify memory or the kernel can clear its .bss.
                start = symbols['__kernel_start']
                dump = f'{name}-loaded.bin'
                lines += [f'hbreak *{start:#x}', 'continue', 'delete breakpoints',
                          f'dump binary memory {dump} {start:#x} {start + len(expected_kernel):#x}']
            elif legacy:
                # Stop after a valid BIOS reply but before its size branch.
                # Force a legacy response so the real assembly normalization
                # runs, rather than merely injecting already-normalized data.
                lines += [f'hbreak *{symbols["memory_detect.response_size"]:#x}',
                          'continue', 'delete breakpoints', 'set $ecx = 20',
                          f'set {{unsigned int}}{symbols["_e820_map"] + 20:#x} = 0']
            else:
                data = build / f'{name}-e820.bin'
                data.write_bytes(b''.join(struct.pack('<QQII', *entry) for entry in fixture))
                lines += [f'hbreak *{symbols["_boot_memory_check"]:#x}',
                          'continue', 'delete breakpoints',
                          f'restore {data.name} binary {symbols["_e820_map"]:#x}',
                          f'set {{unsigned short}}{symbols["_e820_entry_count"]:#x} = {len(fixture)}']
                if reject:
                    # These entire regions must remain untouched on rejection,
                    # including the stack which the old path used prematurely.
                    bss_marker = b'\xa5' * (symbols['__bss_end'] - symbols['__bss_start'])
                    stack_marker = b'\x5a' * (symbols['__kernel_stack_top'] - symbols['__kernel_stack_bottom'])
                    for label, address, data in [('bss', symbols['__bss_start'], bss_marker),
                                                  ('stack', symbols['__kernel_stack_bottom'], stack_marker)]:
                        path = build / f'{name}-{label}-marker.bin'
                        path.write_bytes(data)
                        lines.append(f'restore {path.name} binary {address:#x}')
            lines += ['detach', 'quit']
            commands = build / f'{name}-gdb.txt'
            commands.write_text('\n'.join(lines) + '\n')
            result = subprocess.run([str(environment.gdb), '-q', '-nx', '-batch', '-x', str(commands)],
                                    cwd=build, capture_output=True, text=True, timeout=20,
                                    creationflags=HIDDEN)
            (build / f'{name}-gdb.log').write_text(result.stdout + result.stderr)
            assert result.returncode == 0, result
            if expected_kernel is not None:
                assert (build / dump).read_bytes() == expected_kernel, 'loaded image differs from disk'
        else:
            guest.qmp('cont')
        expected = ('Boot memory panic:' if reject else
                    'Unsupported CPU: i686 required' if cpu else 'Kernel started.')
        deadline = time.monotonic() + 10
        while True:
            time.sleep(0.2)
            guest.qmp('stop')
            # Early VGA memory can contain arbitrary bytes until BIOS sets text mode.
            raw = guest.read(0xb8000, 4000, 'vga')[::2].decode('ascii', errors='replace')
            screen = '\n'.join(raw[i:i + 80].rstrip() for i in range(0, 2000, 80))
            if expected in screen:
                break
            assert time.monotonic() < deadline, screen
            guest.qmp('cont')
        (build / f'{name}-screen.txt').write_text(screen, encoding='utf-8')
        registers = guest.monitor('info registers')
        (build / f'{name}-registers.txt').write_text(registers)
        if reject or cpu:
            assert expected in screen and 'Kernel started.' not in screen, screen
            assert 'HLT=1' in registers
            assert int(re.search(r'EFL=([0-9a-fA-F]+)', registers)[1], 16) & 0x200 == 0
            if reject:
                assert guest.read(symbols['__bss_start'], len(bss_marker), 'bss-after') == bss_marker
                assert guest.read(symbols['__kernel_stack_bottom'], len(stack_marker), 'stack-after') == stack_marker
            before = registers
            guest.qmp('cont')
            time.sleep(0.15)
            guest.qmp('stop')
            assert guest.monitor('info registers') == before, 'rejected boot did not remain halted'
        else:
            assert 'VMM ready:' in screen and 'Kernel started.' in screen, screen
            assert not any(word in screen for word in ('panic', 'failed', 'Exception')), screen
            if environment.cache.get('XNF_BUILD_TESTS') != 'ON':
                for diagnostic in ('E820 memory map:', 'XNF physical memory map:', 'Identity mapped physical range:'):
                    assert diagnostic not in screen, screen
            assert 'CR0=80010011' in registers and 'CR4=00000000' in registers
            if legacy:
                assert guest.value('_e820_map') == 0  # First BIOS range starts at physical zero.
                attributes = struct.unpack('<I', guest.read(symbols['_e820_map'] + 20, 4, 'legacy-attributes'))[0]
                assert attributes == 1, 'legacy entry was not normalized to enabled'
            ticks = guest.value('_timer_ticks')
            guest.qmp('cont')
            time.sleep(0.15)
            guest.qmp('stop')
            assert guest.value('_timer_ticks') > ticks
        guest.qmp('quit')
        guest.process.wait(timeout=5)
        log = (build / f'{name}-qemu.log').read_text()
        assert not re.search(r'check_exception|Triple fault|v=(?:0d|0e|08)', log, re.I)
        assert log.count('CPU Reset') == 2
        print(f'{name}: PASS' + ('; .bss and final stack unchanged' if reject else ''))
    finally:
        guest.close()


if __name__ == '__main__':
    environment = configure(__doc__, require_tests=False)
    build, symbols = environment.build, environment.symbols
    assert environment.gdb.exists(), 'Pass --gdb PATH for bootstrap safety tests'
    test_build = environment.cache.get('XNF_BUILD_TESTS') == 'ON'
    for symbol in ('_hello_test_image', '_display_e820_map', '_memblock_dump'):
        assert (symbol in symbols) == test_build, symbol
    run_case('boot-128m')
    run_case('boot-512m', ram=512)
    large_image, expected_kernel = make_large_image()
    assert len(expected_kernel) // 512 > 127
    run_case('boot-multichunk', disk_image=large_image, expected_kernel=expected_kernel)
    run_case('boot-486-rejected', cpu='486')
    run_case('boot-pentium-rejected', cpu='pentium')
    run_case('boot-legacy-e820', legacy=True)
    usable = [(0, 0x9fc00, 1, 1), (0x100000, 0x7f00000, 1, 1)]
    run_case('boot-disabled-reservation', fixture=usable + [(symbols['__bss_start'], 4096, 2, 0)])
    run_case('boot-bss-reserved', fixture=usable + [(symbols['__bss_start'], 4096, 2, 1)], reject=True)
    run_case('boot-stack-reserved', fixture=usable + [(symbols['__kernel_stack_bottom'], 4096, 2, 1)], reject=True)
    run_case('boot-gap', fixture=[(0, symbols['__bss_start'], 1, 1),
                                (symbols['__bss_start'] + 4096, 0x9fc00 - symbols['__bss_start'] - 4096, 1, 1)],
             reject=True)
    run_case('boot-disabled-ram', fixture=[(0, 0x9fc00, 1, 0)], reject=True)
    run_case('boot-overflow', fixture=usable + [(0xfffffffffffffff0, 4096, 1, 1)], reject=True)
