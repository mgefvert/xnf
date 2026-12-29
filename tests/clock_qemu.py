"""Verify sys: navigation, volume enumeration, and both clock files in QEMU."""

from datetime import datetime, timezone
import re
import sys

sys.dont_write_bytecode = True
from qemu_test import advance_until, configure, type_keys

BASE = datetime(2040, 2, 29, 12, 34, tzinfo=timezone.utc)


def run_case(environment, ram):
    guest = environment.guest(f'clock-{ram}m', ram, rtc='base=2040-02-29T12:34:00,clock=vm')
    try:
        def rows():
            raw = guest.read(0xb8000, 4000, 'screen')[::2]
            return [row for start in range(0, len(raw), 80)
                    if (row := raw[start:start + 80].rstrip(b' '))]

        def expect(prompt, outputs=()):
            def ready():
                lines = rows()
                return lines and lines[-1] == prompt and all(line in lines for line in outputs)
            advance_until(guest, ready, f'expected {prompt!r} after {outputs!r}')
            return rows()

        def command(text):
            keys = {' ': ('spc',), ':': ('shift', 'semicolon'), '/': ('slash',), '.': ('dot',)}
            type_keys(guest, *(keys.get(char, (char,)) for char in text), ('ret',))

        expect(b'boot:\\>')
        command('lsvol')
        expect(b'boot:\\>', (b'boot:', b'sys:'))
        command('cat sys:/clock/rtc')
        stamp = expect(b'boot:\\>')[-2]
        assert re.fullmatch(rb'2040-02-29 12:34:[0-5]\d UTC', stamp), stamp
        command('cd sys:')
        expect(b'sys:\\>')
        command('ls')
        expect(b'sys:\\>', (b'clock\\',))
        command('cd clock')
        expect(b'sys:\\clock>')
        command('ls')
        expect(b'sys:\\clock>', (b'rtc', b'usec'))
        command('cat usec')
        first = int(expect(b'sys:\\clock>')[-2])
        command('cat usec')
        second = int(expect(b'sys:\\clock>')[-2])
        base = int(BASE.timestamp()) * 1_000_000
        assert base <= first < second < base + 60_000_000, (first, second)
        command('cd ..')
        expect(b'sys:\\>')
        command('cd boot:')
        expect(b'boot:\\>')

        ticks = guest.value('_timer_ticks')
        advance_until(guest, lambda: guest.value('_timer_ticks') - ticks >= 10, 'timer stopped')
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
    env = configure(__doc__, require_tests=False)
    assert env.cache.get('XNF_BUILD_TESTS') != 'ON', 'Use a normal build to test the shell'
    for memory in (128, 512):
        run_case(env, memory)
