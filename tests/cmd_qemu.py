"""Boot cmd.x from the embedded volume and drive its commands through PS/2."""

import re
import sys

sys.dont_write_bytecode = True
from qemu_test import advance_until, configure, type_keys


def run_case(environment, ram):
    guest = environment.guest(f'cmd-{ram}m', ram)
    try:
        def rows():
            raw = guest.read(0xb8000, 4000, 'screen')[::2]
            return [row.rstrip(b' ') for index in range(0, len(raw), 80)
                    if (row := raw[index:index + 80]).strip()]

        def expect(output, prompt=b'boot:\\>'):
            def ready():
                screen = rows()
                return screen and screen[-1] == prompt and all(row in screen for row in output)
            advance_until(guest, ready, f'expected {output!r} and {prompt!r}')

        def command(text):
            qcodes = {' ': 'spc', '.': 'dot'}
            type_keys(guest, *((qcodes.get(char, char),) for char in text), ('ret',))

        expect([b'XNF command shell'])
        command('ls')
        expect([b'cmd.x', b'docs\\', b'readme.txt'])
        command('cat readme.txt')
        expect([b'Welcome to XNF.', b'This file lives on the embedded boot: volume.'])
        command('cd docs')
        expect([], b'boot:\\docs>')
        command('ls')
        expect([b'cmd.txt'], b'boot:\\docs>')
        command('cat cmd.txt')
        expect([b'ls [directory] lists files and directories.'], b'boot:\\docs>')
        command('cd missing')
        expect([b'cd: cannot open directory'], b'boot:\\docs>')
        command('cd ..')
        expect([])
        command('exit')
        advance_until(guest, lambda: any(re.fullmatch(rb'\[process \d+\] exited', row) for row in rows())
                      and guest.value('_exited') == 0, 'shell process did not exit')
        assert guest.value('_current') == environment.symbols['_idle']
        assert guest.value('_terminal_read_wait_queue') == 0
        registers = guest.monitor('info registers')
        assert 'CR0=80010011' in registers and 'CR4=00000000' in registers
        cr3 = int(re.search(r'CR3=([0-9a-fA-F]+)', registers)[1], 16)
        assert cr3 == guest.value('_paging_directory_physical')
        ticks = guest.value('_timer_ticks')
        advance_until(guest, lambda: guest.value('_timer_ticks') - ticks >= 10, 'timer stopped')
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
    assert env.cache.get('XNF_BUILD_TESTS') != 'ON', 'Use the normal build to boot cmd.x'
    for memory in (128, 512):
        run_case(env, memory)
