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
    image = fixture_dir / 'xnf.img'
    payload = (build / 'kernel.bin').read_bytes()

    # Exceed the former [0x10000, 0xa0000) load window and force a
    # partial final sector. Vary bytes across sectors and chunk boundaries.
    minimum_bytes = 0x90000 + 512 - 19
    payload += bytes((offset // 512 * 31 + offset) & 0xff
                     for offset in range(len(payload), minimum_bytes))
    kernel.write_bytes(payload)
    subprocess.run([sys.executable, str(source / 'cmake/build_disk_image.py'),
                    str(build / 'boot.bin'), str(build / 'stage2.bin'), str(kernel),
                    str(build / 'boot_volume.bin'), str(build / 'kernel_linked.exe'),
                    environment.cache['KERNEL_NM'], str(image)], check=True)
    return image, payload


def run_case(name, ram=128, cpu=None, fixture=None, reject=False, legacy=False,
             disk_image=None, expected_kernel=None, kernel_check=False):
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
                # Snapshot both destinations before kernel initialization.
                start = symbols['__kernel_start']
                dump = f'{name}-loaded.bin'
                module = (build / 'boot_volume.bin').read_bytes()
                module_base = max(symbols['__kernel_end'], (start + len(expected_kernel) + 4095) & ~4095)
                module_end = (module_base + len(module) + 4095) & ~4095
                module_dump = f'{name}-module.bin'
                lines += [f'hbreak *{start:#x}', 'continue', 'delete breakpoints',
                          f'dump binary memory {dump} {start:#x} {start + len(expected_kernel):#x}',
                          f'dump binary memory {module_dump} {module_base:#x} {module_end:#x}']
            elif legacy:
                # Stop after a valid BIOS reply but before its size branch.
                # Force a legacy response so the real assembly normalization
                # runs, rather than merely injecting already-normalized data.
                lines += [f'hbreak *{stage2["memory_detect_response_size"]:#x}',
                          'continue', 'delete breakpoints', 'set $ecx = 20',
                          f'set {{unsigned int}}{stage2["stage2_map"] + 20:#x} = 0']
            else:
                data = build / f'{name}-e820.bin'
                data.write_bytes(b''.join(struct.pack('<QQII', *entry) for entry in fixture))
                check = symbols['_boot_memory_check'] if kernel_check else stage2['stage2_validate_entry']
                lines += [f'hbreak *{check:#x}',
                          'continue', 'delete breakpoints',
                          f'restore {data.name} binary {stage2["stage2_map"]:#x}',
                          f'set {{unsigned short}}{stage2["stage2_map_count"]:#x} = {len(fixture)}']
                if reject:
                    markers = [
                        ('bss', symbols['__bss_start'],
                         b'\xa5' * (symbols['__bss_end'] - symbols['__bss_start'])),
                        ('stack', symbols['__kernel_stack_bottom'],
                         b'\x5a' * (symbols['__kernel_stack_top'] - symbols['__kernel_stack_bottom'])),
                    ]
                    if not kernel_check:
                        markers += [('kernel', symbols['__kernel_start'], b'\x93' * 4096),
                                    ('module', symbols['__kernel_end'], b'\x37' * 4096)]
                    for label, address, marker in markers:
                        path = build / f'{name}-{label}-marker.bin'
                        path.write_bytes(marker)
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
                assert (build / module_dump).read_bytes() == module.ljust(module_end - module_base, b'\0')
        else:
            guest.qmp('cont')
        expected = ('Boot memory panic:' if reject else
                    'Unsupported CPU: i686 required' if cpu else
                    'Kernel started.' if test_build else 'boot:\\>')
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
                for label, address, marker in markers:
                    assert guest.read(address, len(marker), f'{label}-after') == marker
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
    stage2 = {}
    for line in subprocess.check_output([environment.cache['KERNEL_NM'], '-n',
                                         str(build / 'stage2_linked.exe')], text=True).splitlines():
        parts = line.split()
        if len(parts) == 3:
            stage2[parts[2]] = int(parts[0], 16)
    test_build = environment.cache.get('XNF_BUILD_TESTS') == 'ON'
    for symbol in ('_hello_test_image', '_display_e820_map', '_memblock_dump'):
        assert (symbol in symbols) == test_build, symbol
    run_case('boot-128m')
    run_case('boot-512m', ram=512)
    large_image, expected_kernel = make_large_image()
    assert len(expected_kernel) > 0x90000
    run_case('boot-multichunk', disk_image=large_image, expected_kernel=expected_kernel)
    run_case('boot-486-rejected', cpu='486')
    run_case('boot-pentium-rejected', cpu='pentium')
    run_case('boot-legacy-e820', legacy=True)
    usable = [(0, 0x9fc00, 1, 1), (0x100000, 0x7f00000, 1, 1)]
    run_case('boot-disabled-reservation', fixture=usable + [(symbols['__bss_start'], 4096, 2, 0)])
    run_case('boot-bss-reserved', fixture=usable + [(symbols['__bss_start'], 4096, 2, 1)], reject=True)
    run_case('boot-stack-reserved', fixture=usable + [(symbols['__kernel_stack_bottom'], 4096, 2, 1)], reject=True)
    run_case('boot-module-reserved', fixture=usable + [(symbols['__kernel_end'], 4096, 2, 1)], reject=True)
    run_case('boot-kernel-recheck', fixture=usable + [(symbols['__bss_start'], 4096, 2, 1)],
             reject=True, kernel_check=True)
    hole = symbols['__bss_start']
    run_case('boot-gap', fixture=[usable[0], (0x100000, hole - 0x100000, 1, 1),
                                (hole + 4096, 0x8000000 - hole - 4096, 1, 1)], reject=True)
    run_case('boot-disabled-ram', fixture=[(0, 0x9fc00, 1, 0)], reject=True)
    run_case('boot-overflow', fixture=usable + [(0xfffffffffffffff0, 4096, 1, 1)], reject=True)
