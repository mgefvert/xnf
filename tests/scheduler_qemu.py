"""Verify kernel scheduling, ring-3 preemption, syscalls, and process lifetime.

Run with python tests/scheduler_qemu.py --build cmake-build-tests.
QEMU/GDB snapshots and logs remain in the build directory.
"""
import re
import socket
import struct
import subprocess
import sys
import time

sys.dont_write_bytecode = True
from qemu_test import configure, HIDDEN


def check_user_preemption(log, entry, size, kernel_cr3):
    # QEMU records the interrupted CPL, EIP, registers and CR3 before IRQ0
    # enters its gate. Require real kernel time between two advancing user slices.
    samples = []
    for trace in re.split(r'(?m)^\s*\d+: ', log):
        irq = re.match(r'v=20 .*?cpl=([03]) IP=([0-9a-f]+):([0-9a-f]+)', trace)
        if not irq:
            continue
        cpl, cs, eip = (int(field, 16) for field in irq.groups())
        cr3 = int(re.search(r'CR3=([0-9a-f]+)', trace, re.I)[1], 16)
        if cpl == 3:
            assert cs == 0x1b and entry <= eip < entry + size
            assert cr3 != kernel_cr3 and cr3 != 0 and cr3 & 0xfff == 0
            count = int(re.search(r'EBX=([0-9a-f]+)', trace, re.I)[1], 16)
            samples.append((cr3, count))
        else:
            assert cr3 == kernel_cr3
            samples.append((kernel_cr3, None))
    user_samples = [(index, cr3, count) for index, (cr3, count) in enumerate(samples)
                    if count is not None]
    assert len(user_samples) >= 3, 'missing repeated ring-3 IRQ0 entries'
    resumed = 0
    for (first, cr3, count), (second, next_cr3, next_count) in zip(user_samples, user_samples[1:]):
        assert next_cr3 == cr3, 'user process resumed under a different CR3'
        # QEMU can log the same interrupted instruction again when the host
        # pauses the VM. Count samples only when the user loop moved forward.
        if next_count == count:
            continue
        assert (kernel_cr3, None) in samples[first + 1:second], 'IRQ0 never preempted to the kernel'
        resumed += 1
    assert resumed >= 2, 'user code did not repeatedly advance after IRQ0'


def run_case(environment, mode, ram):
    build, symbols = environment.build, environment.symbols
    with socket.socket() as endpoint:
        endpoint.bind(('127.0.0.1', 0))
        port = endpoint.getsockname()[1]
    guest = environment.guest(f'scheduler-{mode}-{ram}m', ram, port)
    try:
        boot_deadline = time.monotonic() + 10
        while True:
            guest.qmp('cont')
            time.sleep(0.2)
            guest.qmp('stop')
            raw = guest.read(0xb8000, 4000, 'boot-vga')[::2]
            if b'Kernel started.' in raw:
                break
            assert time.monotonic() < boot_deadline, raw.decode('ascii', errors='replace')
        if mode == 'lifecycle':
            page_counters = ('_free_pages', '_free_virtual_pages')
            free_before = tuple(guest.value(counter) for counter in page_counters)
        if mode == 'syscalls':
            ownership = {symbol: guest.read(symbols[symbol], size, f'before-{symbol}')
                         for symbol, size in (('_bitmap', 128 * 1024), ('_occupied', 8192),
                                              ('_heads', 8192), ('_tails', 8192),
                                              ('_heap_allocations', 4), ('_heap_pages', 4))}
        commands = build / f'{guest.name}-gdb.txt'
        commands.write_text('\n'.join([
            'set pagination off', 'set confirm off', 'set architecture i386',
            f'target remote 127.0.0.1:{port}',
            # Do not abandon IRQ0 before its EOI: the PIC would suppress
            # subsequent timer delivery and make the preemption test hang.
            f'hbreak *{symbols["_interrupts_enable_and_halt"]:#x}',
            'continue', 'delete breakpoints',
            f'set $esp = {symbols["__kernel_stack_top"] - 4:#x}',
            'set {unsigned int}$esp = 0',
            f'set $eip = {symbols["_scheduler_test_" + mode]:#x}',
            'detach', 'quit',
        ]) + '\n')
        result = subprocess.run([str(environment.gdb), '-q', '-nx', '-batch', '-x', str(commands)],
                                capture_output=True, text=True, timeout=20, creationflags=HIDDEN)
        (build / f'{guest.name}-gdb.log').write_text(result.stdout + result.stderr)
        assert result.returncode == 0 and not re.search(r'^.*Error', result.stderr, re.M), result
        deadline = time.monotonic() + 20
        expected_stage = {'cooperative': 1, 'preemptive': 2, 'failure': 3,
                          'syncsleep': 5, 'lifecycle': 6, 'wait': 7, 'user': 8,
                          'syscalls': 9}[mode]
        saw_idle = False
        while True:
            time.sleep(0.2)
            guest.qmp('stop')
            stage = guest.value('_scheduler_test_stage')
            error = guest.value('_scheduler_test_error')
            assert error == 0, f'guest scheduler test failed with error {error}'
            if mode == 'syncsleep' and stage == 4 and guest.value('_current') == symbols['_idle']:
                saw_idle = True
            if stage == expected_stage:
                if mode != 'lifecycle' or (
                    guest.value('_current') == symbols['_idle'] and
                    tuple(guest.value(counter) for counter in page_counters) == free_before
                ):
                    break
            assert time.monotonic() < deadline, 'scheduler did not make progress'
            guest.qmp('cont')
        if mode in ('cooperative', 'preemptive'):
            stack_data = guest.read(symbols['_scheduler_test_stacks'], 8, 'stacks')
            first_stack, second_stack = struct.unpack('<II', stack_data)
            assert first_stack and second_stack and abs(first_stack - second_stack) >= 4096
        if mode == 'preemptive':
            counts_before = struct.unpack('<II', guest.read(symbols['_scheduler_test_counts'], 8, 'counts-before'))
            ticks = guest.value('_timer_ticks')
            guest.qmp('cont')
            time.sleep(0.5)
            guest.qmp('stop')
            counts_after = struct.unpack('<II', guest.read(symbols['_scheduler_test_counts'], 8, 'counts-after'))
            assert all(after > before for before, after in zip(counts_before, counts_after)), (counts_before, counts_after)
            assert guest.value('_timer_ticks') > ticks
            assert guest.value('_scheduler_test_error') == 0
        if mode == 'syncsleep':
            assert saw_idle, 'all sleeping threads did not reach idle'
            assert guest.value('_timer_ticks') < 1000, 'tick counter did not wrap'
            raw = guest.read(0xb8000, 4000, 'output')[::2].decode('ascii')
            lines = [raw[i:i + 80].rstrip() for i in range(0, 2000, 80)]
            assert lines.count('AAAAAAAAAA') == 8 and lines.count('BBBBBBBBBB') == 8, lines
        if mode == 'lifecycle':
            assert guest.read(symbols['_bootstrap_finished'], 1, 'bootstrap') == b'\x01'
            ticks = guest.value('_timer_ticks')
            guest.qmp('cont')
            time.sleep(0.2)
            guest.qmp('stop')
            assert guest.value('_current') == symbols['_idle']
            assert guest.value('_timer_ticks') > ticks
            assert tuple(guest.value(counter) for counter in page_counters) == free_before
        kernel_cr3 = guest.value('_paging_directory_physical')
        if mode == 'user':
            entry = guest.value('_builtin_hello_image')
            size = symbols['_user_preempt_end'] - symbols['_user_preempt_start']
            before = guest.value('_scheduler_test_counts')
            guest.qmp('cont')
            time.sleep(0.4)
            guest.qmp('stop')
            assert guest.value('_scheduler_test_counts') != before
            assert guest.value('_scheduler_test_error') == 0
        if mode == 'syscalls':
            raw = guest.read(0xb8000, 4000, 'console')[::2].decode('ascii')
            # The accessible first byte of the text-to-hole probe is zero.
            # It must never reach VGA, even before the second page is checked.
            assert '\x00' not in raw, 'invalid write produced partial output'
            assert raw.count('Write and exit OK') == 1, raw
            lifecycle = re.findall(r'\[process (\d+)\] (started|exited)', raw)
            assert len(lifecycle) == 8, raw
            for (start, started), (end, exited) in zip(lifecycle[::2], lifecycle[1::2]):
                assert start == end and (started, exited) == ('started', 'exited'), raw
            assert 'Bad pointers rejected' in raw, raw
            assert 'User fault 14: Page Fault' in raw and 'User fault 6: Invalid Opcode' in raw, raw
            assert 'Exception' not in raw and 'panic' not in raw, raw
            assert guest.value('_exited') == 0
            for symbol, expected in ownership.items():
                assert guest.read(symbols[symbol], len(expected), f'after-{symbol}') == expected, symbol
            ticks = guest.value('_timer_ticks')
            guest.qmp('cont')
            time.sleep(0.2)
            guest.qmp('stop')
            assert guest.value('_timer_ticks') > ticks
        registers = guest.monitor('info registers')
        assert 'CR0=80010011' in registers and 'CR4=00000000' in registers
        if mode != 'user':
            assert int(re.search(r'CR3=([0-9a-fA-F]+)', registers)[1], 16) == kernel_cr3
        guest.qmp('quit')
        guest.process.wait(timeout=5)
        log = (build / f'{guest.name}-qemu.log').read_text()
        assert 'Triple fault' not in log and log.count('CPU Reset') == 2
        faults = [(int(v, 16), int(e, 16), int(cpl))
                  for v, e, cpl in re.findall(r'v=([0-9a-f]{2}) e=([0-9a-f]+) i=\d+ cpl=(\d)', log, re.I)
                  if int(v, 16) < 32]
        assert faults == ([(14, 5, 3), (6, 0, 3)] if mode == 'syscalls' else []), faults
        if mode == 'user':
            check_user_preemption(log, entry, size, kernel_cr3)
        print(f'{guest.name}: PASS')
    finally:
        guest.close()


if __name__ == '__main__':
    env = configure(__doc__)
    assert env.gdb.exists(), 'Scheduler tests require GDB; pass --gdb PATH'
    for memory in (128, 512):
        run_case(env, 'cooperative', memory)
        run_case(env, 'preemptive', memory)
        run_case(env, 'syncsleep', memory)
        run_case(env, 'lifecycle', memory)
        run_case(env, 'wait', memory)
        run_case(env, 'user', memory)
        run_case(env, 'syscalls', memory)
    run_case(env, 'failure', 128)
