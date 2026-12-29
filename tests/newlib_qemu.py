"""Verify Newlib allocation, read-only streams, EOF and errno in ring 3."""

import re
import socket
import sys

sys.dont_write_bytecode = True
from qemu_test import advance_until, configure, gdb_run


def run_case(environment, ram):
    symbols = environment.symbols
    with socket.socket() as endpoint:
        endpoint.bind(('127.0.0.1', 0))
        port = endpoint.getsockname()[1]
    guest = environment.guest(f'newlib-{ram}m', ram, port)
    try:
        def screen():
            return guest.read(0xb8000, 4000, 'screen')[::2]

        advance_until(guest, lambda: b'Kernel started.' in screen(), 'kernel did not initialize')
        gdb_run(environment, guest, port, 'start', [
            f'hbreak *{symbols["_interrupts_enable_and_halt"]:#x}',
            'continue', 'delete breakpoints',
            f'set $esp = {symbols["__kernel_stack_top"] - 4:#x}',
            'set {unsigned int}$esp = 0',
            f'set $eip = {symbols["_newlib_test_start"]:#x}',
        ])
        advance_until(guest, lambda: guest.value('_newlib_test_done') == 1, 'Newlib probe did not finish')
        raw = screen()
        assert re.search(rb'\[process (\d+)\] started.*Newlib malloc/free, file I/O, EOF and ENOENT OK'
                         rb' +.*\[process \1\] exited', raw), raw
        assert b'panic' not in raw and b'Exception' not in raw, raw
        ticks = guest.value('_timer_ticks')
        advance_until(guest, lambda: guest.value('_timer_ticks') - ticks >= 10, 'timer stopped')
        registers = guest.monitor('info registers')
        assert 'CR0=80010011' in registers and 'CR4=00000000' in registers
        cr3 = int(re.search(r'CR3=([0-9a-fA-F]+)', registers)[1], 16)
        assert cr3 == guest.value('_paging_directory_physical')
        guest.qmp('quit')
        guest.process.wait(timeout=5)
        log = (environment.build / f'{guest.name}-qemu.log').read_text()
        assert 'Triple fault' not in log and log.count('CPU Reset') == 2
        assert re.search(r'v=80 .*cpl=3', log), 'no ring-3 syscall'
        assert not any(int(vector, 16) < 32 for vector in re.findall(r'v=([0-9a-f]{2}) e=', log, re.I))
        print(f'{guest.name}: PASS (Newlib malloc/free, file I/O, EOF and ENOENT)')
    finally:
        guest.close()


if __name__ == '__main__':
    env = configure(__doc__)
    assert env.cache.get('XNF_NEWLIB_ARCHIVE'), 'Configure with -DXNF_NEWLIB_ARCHIVE=PATH first'
    assert env.gdb.exists(), 'Newlib checks require GDB; pass --gdb PATH'
    link_map = (env.build / 'newlib-probe' / 'newlib.map').read_text()
    for member, symbol in (('malloc', 'malloc'), ('fopen', 'fopen'), ('fread', 'fread'), ('fclose', 'fclose')):
        assert re.search(rf'libnewlib_probe\.a\({member}\.obj\)\s+.*probe\.obj\s+\(_?{symbol}\)', link_map)
    for memory in (128, 512):
        run_case(env, memory)
