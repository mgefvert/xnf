"""Check interactive hello and quiet idle: python tests/hello_qemu.py --build cmake-build-debug.

Test builds also queue keys before starting hello through GDB. Snapshots and
logs stay in the selected build directory.
"""
import re
import socket
import subprocess
import sys
import time

sys.dont_write_bytecode = True
from qemu_test import configure, HIDDEN


def advance_until(guest, condition, failure):
    deadline = time.monotonic() + 10
    while not condition():
        assert time.monotonic() < deadline, failure
        guest.qmp('cont')
        time.sleep(0.1)
        guest.qmp('stop')


def type_name(guest, edit):
    keys = [('shift', 'a'), ('d',)]
    if edit:
        keys += [('x',), ('backspace',)]
    keys += [('a',), ('ret',)]
    guest.qmp('cont')
    for chord in keys:
        guest.qmp('send-key', keys=[{'type': 'qcode', 'data': key} for key in chord],
                  **{'hold-time': 35})
        time.sleep(0.075)
    guest.qmp('stop')


def run_case(environment, ram, input_before=False):
    build, symbols = environment.build, environment.symbols
    test_build = environment.cache.get('XNF_BUILD_TESTS') == 'ON'
    port = None
    if test_build:
        with socket.socket() as endpoint:
            endpoint.bind(('127.0.0.1', 0))
            port = endpoint.getsockname()[1]
    timing = 'before' if input_before else 'after'
    guest = environment.guest(f'hello-{ram}m-input-{timing}', ram, port)
    try:
        def screen(label):
            return guest.read(0xb8000, 4000, label)[::2]

        advance_until(guest, lambda: b'Kernel started.' in screen('boot-screen'),
                      'kernel did not initialize')
        assert b'keyboard unavailable' not in screen('boot-screen')
        if test_build:
            page_counters = ('_free_pages', '_free_virtual_pages')
            free_before = tuple(guest.value(counter) for counter in page_counters)
        if input_before:
            assert test_build and guest.value('_keyboard_wait_queue') == 0
            type_name(guest, edit=False)
            # The reader has not been started. Wait for the complete make
            # sequence in the IRQ ring, independent of key release timing.
            def buffered():
                count = guest.value('_keyboard_count')
                if count < 5:
                    return False
                scans = guest.read(symbols['_scancodes'], count, 'buffered')
                return [scan for scan in scans if scan < 0x80] == [0x2a, 0x1e, 0x20, 0x1e, 0x1c]

            advance_until(guest, buffered, 'name was not queued before starting hello')
        if test_build:
            # Wait for the normal idle entry so no PIC IRQ is left in service
            # when the disposable guest abandons its original call stack.
            commands = build / f'{guest.name}-gdb.txt'
            commands.write_text('\n'.join([
                'set pagination off', 'set confirm off', 'set architecture i386',
                f'target remote 127.0.0.1:{port}',
                f'hbreak *{symbols["_interrupts_enable_and_halt"]:#x}',
                'continue', 'delete breakpoints',
                f'set $esp = {symbols["__kernel_stack_top"] - 4:#x}',
                'set {unsigned int}$esp = 0',
                f'set $eip = {symbols["_kernel_demo_start"]:#x}', 'detach', 'quit',
            ]) + '\n')
            result = subprocess.run([str(environment.gdb), '-q', '-nx', '-batch', '-x', str(commands)],
                                    capture_output=True, text=True, timeout=20, creationflags=HIDDEN)
            (build / f'{guest.name}-gdb.log').write_text(result.stdout + result.stderr)
            assert result.returncode == 0 and not re.search(r'^.*Error', result.stderr, re.M), result
            guest.qmp('stop')

        if not input_before:
            advance_until(guest, lambda: guest.value('_keyboard_wait_queue') != 0,
                          'hello did not block in console_read')
            waiting_screen = screen('waiting')
            assert b'Name? ' in waiting_screen
            waiting = guest.value('_keyboard_wait_queue')
            ticks = guest.value('_timer_ticks')
            advance_until(guest, lambda: guest.value('_timer_ticks') - ticks >= 110,
                          'timer stopped while hello waited for keyboard input')
            assert guest.value('_keyboard_wait_queue') == waiting
            assert guest.value('_current') == symbols['_idle']
            assert screen('still-waiting') == waiting_screen, 'console changed while waiting'
            type_name(guest, edit=True)

        def greeted_and_exited():
            raw = screen('greeting')
            return re.search(rb'\[process (\d+)\] started.*Name\? .*HELLO Ada!'
                             rb'.*\[process \1\] exited', raw) is not None

        advance_until(guest, greeted_and_exited, 'hello did not greet Ada and exit')
        assert guest.value('_keyboard_wait_queue') == 0
        assert guest.read(symbols['_bootstrap_finished'], 1, 'bootstrap') == b'\x01'
        final = screen('after-exit')
        assert b'Name? Ada' in final and final.count(b'HELLO Ada!') == 1, final
        assert not any(word in final for word in (b'panic', b'Exception', b'failed')), final
        ticks = guest.value('_timer_ticks')
        advance_until(guest, lambda: guest.value('_timer_ticks') - ticks >= 110,
                      'timer stopped after hello exited')
        assert guest.value('_current') == symbols['_idle']
        assert screen('still-idle') == final, 'console changed after hello exited'
        if test_build:
            assert tuple(guest.value(counter) for counter in page_counters) == free_before
        registers = guest.monitor('info registers')
        assert 'CR0=80010011' in registers and 'CR4=00000000' in registers
        assert int(re.search(r'CR3=([0-9a-fA-F]+)', registers)[1], 16) == guest.value('_paging_directory_physical')
        guest.qmp('quit')
        guest.process.wait(timeout=5)
        log = (build / f'{guest.name}-qemu.log').read_text()
        assert 'Triple fault' not in log and log.count('CPU Reset') == 2
        assert re.search(r'v=21 e=', log, re.I), 'no hardware keyboard IRQ recorded'
        faults = [int(v, 16) for v in re.findall(r'v=([0-9a-f]{2}) e=[0-9a-f]+', log, re.I) if int(v, 16) < 32]
        assert not faults, faults
        print(f'{guest.name}: PASS; hello read Ada and exited, console stays quiet')
    finally:
        guest.close()


if __name__ == '__main__':
    env = configure(__doc__, require_tests=False)
    if env.cache.get('XNF_BUILD_TESTS') == 'ON':
        assert env.gdb.exists(), 'Test-build hello checks require GDB; pass --gdb PATH'
    for memory in (128, 512):
        run_case(env, memory)
        if env.cache.get('XNF_BUILD_TESTS') == 'ON':
            run_case(env, memory, input_before=True)
