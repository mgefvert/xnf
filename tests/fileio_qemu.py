"""Verify the embedded FAT32 volume and ring-3 file syscalls in QEMU."""

import re
import socket
import struct
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True
from qemu_test import advance_until, configure, gdb_run


def chain_fixture(build):
    root = build / 'fileio-fixture'
    docs = root / 'docs'
    docs.mkdir(parents=True, exist_ok=True)
    (docs / 'bad.txt').write_bytes(b'cyclic')
    (docs / 'chain.txt').write_bytes(b'A' * 512 + b'B' * 512 + b'C')
    executable = (build / 'cmd.x').read_bytes()
    pe = struct.unpack_from('<I', executable, 60)[0]
    optional = pe + 24
    sections = optional + struct.unpack_from('<H', executable, pe + 20)[0]
    overlap = bytearray(executable)
    # Give the second section the first section's RVA.
    overlap[sections + 40 + 12:sections + 40 + 16] = executable[sections + 12:sections + 16]
    (root / 'overlap.x').write_bytes(overlap)
    truncated = bytearray(executable)
    # Keep the file intact but make a section's declared raw range extend beyond EOF.
    struct.pack_into('<I', truncated, sections + 16, len(executable))
    (root / 'badraw.x').write_bytes(truncated)
    payload = build / 'fileio-chains.bin'
    builder = Path(__file__).resolve().parents[1] / 'cmake' / 'build_boot_volume.py'
    subprocess.run([sys.executable, str(builder), str(root), str(payload)], check=True)
    raw = payload.read_bytes()
    sectors = {struct.unpack_from('<I', raw, offset)[0]: bytearray(raw[offset + 4:offset + 516])
               for offset in range(4, len(raw), 516)}
    reserved, copies = struct.unpack_from('<HB', sectors[0], 14)
    fat_size = struct.unpack_from('<I', sectors[0], 36)[0]
    first_data = reserved + copies * fat_size
    # Find directory and file clusters from their entries, independently of root order.
    def cluster(data, name):
        for offset in range(0, 512, 32):
            if data[offset:offset + 11] == name:
                high = struct.unpack_from('<H', data, offset + 20)[0]
                low = struct.unpack_from('<H', data, offset + 26)[0]
                return high << 16 | low
        raise AssertionError(name)

    docs_cluster = cluster(sectors[first_data], b'DOCS       ')
    entries = sectors[first_data + docs_cluster - 2]
    bad = cluster(entries, b'BAD     TXT')
    first = cluster(entries, b'CHAIN   TXT')
    second, last = first + 1, first + 2
    for copy in range(copies):
        fat = sectors[reserved + copy * fat_size]
        for number, following in ((bad, bad), (first, last), (last, second), (second, 0x0fffffff)):
            struct.pack_into('<I', fat, number * 4, following)
    second_lba, last_lba = first_data + second - 2, first_data + last - 2
    sectors[second_lba], sectors[last_lba] = sectors[last_lba], sectors[second_lba]
    payload.write_bytes(raw[:4] + b''.join(struct.pack('<I', lba) + data
                                           for lba, data in sorted(sectors.items())))
    return payload


def run_case(environment, ram, payload):
    symbols = environment.symbols
    with socket.socket() as endpoint:
        endpoint.bind(('127.0.0.1', 0))
        port = endpoint.getsockname()[1]
    guest = environment.guest(f'fileio-{ram}m', ram, port)
    try:
        def screen():
            return guest.read(0xb8000, 4000, 'screen')[::2]

        advance_until(guest, lambda: b'Kernel started.' in screen(), 'kernel did not initialize')
        gdb_run(environment, guest, port, 'start', [
            f'hbreak *{symbols["_interrupts_enable_and_halt"]:#x}',
            'continue', 'delete breakpoints',
            f'set {{unsigned int}}{symbols["_fileio_test_payload_size"]:#x} = {payload.stat().st_size}',
            f'set $esp = {symbols["__kernel_stack_top"] - 4:#x}',
            'set {unsigned int}$esp = 0',
            f'set $eip = {symbols["_fileio_test_prepare"]:#x}',
            f'hbreak *{symbols["_interrupts_enable_and_halt"]:#x}',
            'continue', 'delete breakpoints',
            f'set $payload = *(unsigned int *){symbols["_fileio_test_payload"]:#x}',
            f'restore {payload.name} binary $payload',
            f'set $esp = {symbols["__kernel_stack_top"] - 4:#x}',
            'set {unsigned int}$esp = 0',
            f'set $eip = {symbols["_fileio_test_start"]:#x}',
        ])
        advance_until(guest, lambda: guest.value('_fileio_test_done') == 1,
                      'file tests did not finish')
        raw = screen()
        expected = Path(__file__).resolve().parents[1] / 'disks' / 'boot' / 'readme.txt'
        lines = expected.read_bytes().splitlines()
        rows = [raw[start:start + 80].rstrip(b' ') for start in range(0, len(raw), 80)]
        first = rows.index(lines[0])
        assert rows[first:first + len(lines)] == lines, raw
        assert b'Boot volume syscalls OK' in raw, raw
        assert not any(word in raw for word in (b'panic', b'Exception', b'failed')), raw

        ticks = guest.value('_timer_ticks')
        advance_until(guest, lambda: guest.value('_timer_ticks') - ticks >= 10,
                      'timer stopped after process cleanup')
        registers = guest.monitor('info registers')
        assert 'CR0=80010011' in registers and 'CR4=00000000' in registers
        assert int(re.search(r'CR3=([0-9a-fA-F]+)', registers)[1], 16) == guest.value('_paging_directory_physical')
        guest.qmp('quit')
        guest.process.wait(timeout=5)
        log = (environment.build / f'{guest.name}-qemu.log').read_text()
        assert 'Triple fault' not in log and log.count('CPU Reset') == 2
        assert not any(int(vector, 16) < 32 for vector in re.findall(r'v=([0-9a-f]{2}) e=', log, re.I))
        print(f'{guest.name}: PASS')
    finally:
        guest.close()


if __name__ == '__main__':
    env = configure(__doc__)
    assert env.gdb.exists(), 'File I/O checks require GDB; pass --gdb PATH'
    fixture = chain_fixture(env.build)
    assert fixture.stat().st_size <= 16384
    for memory in (128, 512):
        run_case(env, memory, fixture)
