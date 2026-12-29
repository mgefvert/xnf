"""Run saytime.x twice from cmd.x against a known QEMU RTC date."""

import re
import sys

sys.dont_write_bytecode = True
from qemu_test import advance_until, configure, type_keys


def run_case(environment, ram):
    # Leap day after 2038 also exercises the full 64-bit time path.
    guest = environment.guest(f'saytime-{ram}m', ram, rtc='base=2040-02-29T12:34:00,clock=vm')
    try:
        def rows():
            raw = guest.read(0xb8000, 4000, 'screen')[::2]
            return [raw[i:i + 80].rstrip(b' ') for i in range(0, len(raw), 80)]

        def at_prompt():
            return next((row for row in reversed(rows()) if row), None) == b'boot:\\>'

        def command(text):
            keys = {' ': 'spc', '.': 'dot'}
            type_keys(guest, *((keys.get(char, char),) for char in text), ('ret',))

        advance_until(guest, at_prompt, 'shell prompt did not appear')
        counters = ('_heap_allocations', '_heap_pages', '_free_pages', '_free_virtual_pages')

        def counts():
            return tuple(guest.value(name) for name in counters)

        baseline = counts()
        for run in (1, 2):
            command('saytime.x')

            def completed():
                screen = rows()
                return at_prompt() and screen.count(b'boot:\\> saytime.x') == run

            advance_until(guest, completed, 'shell did not return after saytime.x')
            screen = rows()
            invocation = max(i for i, row in enumerate(screen) if row == b'boot:\\> saytime.x')
            started, stamp, exited, prompt = screen[invocation + 1:invocation + 5]
            child = re.fullmatch(rb'\[process (\d+)\] started', started)
            assert child and exited == b'[process ' + child[1] + b'] exited', screen
            assert re.fullmatch(rb'2040-02-29 12:34:[0-2]\d UTC', stamp), screen
            assert prompt == b'boot:\\>' and counts() == baseline, screen

        command('missing.x')
        advance_until(guest, lambda: at_prompt() and b'Cannot start program' in rows(),
                      'failed launch left the shell waiting')
        assert counts() == baseline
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
        assert not any(int(vector, 16) < 32 for vector in re.findall(r'v=([0-9a-f]{2}) e=', log, re.I))
        print(f'{guest.name}: PASS')
    finally:
        guest.close()


if __name__ == '__main__':
    env = configure(__doc__, require_tests=False)
    assert env.cache.get('XNF_BUILD_TESTS') != 'ON' and env.cache.get('XNF_NEWLIB_ARCHIVE'), \
        'Use a normal build configured with -DXNF_NEWLIB_ARCHIVE=PATH'
    for memory in (128, 512):
        run_case(env, memory)
