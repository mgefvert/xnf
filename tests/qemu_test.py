"""Shared build discovery and QEMU control for host-side kernel tests.

Discovers tool paths and linked symbols only when configure() is called.
QMP controls execution and snapshots; GDB is used by callers for injected probes.
Importing the module neither parses arguments nor starts processes.
"""
import argparse
import json
import os
import pathlib
import queue
import re
import struct
import subprocess
import threading
import time


HIDDEN = subprocess.CREATE_NO_WINDOW if os.name == 'nt' else 0


def advance_until(guest, condition, failure):
    deadline = time.monotonic() + 10
    while not condition():
        assert time.monotonic() < deadline, failure
        guest.qmp('cont')
        time.sleep(0.1)
        guest.qmp('stop')


def type_keys(guest, *keys):
    guest.qmp('cont')
    for chord in keys:
        guest.qmp('send-key', keys=[{'type': 'qcode', 'data': key} for key in chord],
                  **{'hold-time': 35})
        time.sleep(0.075)
    guest.qmp('stop')


def gdb_run(environment, guest, port, phase, lines):
    commands = environment.build / f'{guest.name}-{phase}-gdb.txt'
    commands.write_text('\n'.join([
        'set pagination off', 'set confirm off', 'set architecture i386',
        f'target remote 127.0.0.1:{port}', *lines, 'detach', 'quit',
    ]) + '\n')
    result = subprocess.run([str(environment.gdb.resolve()), '-q', '-nx', '-batch', '-x', str(commands)],
                            cwd=environment.build, capture_output=True, text=True, timeout=20,
                            creationflags=HIDDEN)
    (environment.build / f'{guest.name}-{phase}-gdb.log').write_text(result.stdout + result.stderr)
    assert result.returncode == 0 and not re.search(r'^.*Error', result.stderr, re.M), result
    guest.qmp('stop')


class TestEnvironment:
    def __init__(self, build, cache, gdb, symbols):
        self.build, self.cache, self.gdb, self.symbols = build, cache, gdb, symbols

    def guest(self, name, ram, port=None, cpu=None, *, disk_image=None, rtc=None):
        return Guest(self, name, ram, port, cpu, disk_image=disk_image, rtc=rtc)


def configure(description, require_tests=True):
    # Read the configured tool paths, not whichever GCC/QEMU happens to be on
    # PATH today. Linked symbols also avoid assumptions about changing layouts.
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument('--build', type=pathlib.Path, default=pathlib.Path('cmake-build-tests'))
    parser.add_argument('--gdb', type=pathlib.Path)
    args = parser.parse_args()
    build = args.build.resolve()
    cache = {}
    for line in (build / 'CMakeCache.txt').read_text().splitlines():
        match = re.match(r'([^:#]+):[^=]+=(.*)', line)
        if match:
            cache[match[1]] = match[2]
    suffix = '.exe' if os.name == 'nt' else ''
    nm = pathlib.Path(cache['KERNEL_C_COMPILER']).parent / ('nm' + suffix)
    gdb = args.gdb or pathlib.Path(cache['KERNEL_C_COMPILER']).parents[2] / 'gdb/win/x64/bin/gdb.exe'
    symbols = {}
    for line in subprocess.check_output([str(nm), '-n', str(build / 'kernel_linked.exe')],
                                        text=True, creationflags=HIDDEN).splitlines():
        parts = line.split()
        if len(parts) == 3:
            symbols[parts[2]] = int(parts[0], 16)

    if require_tests and cache.get('XNF_BUILD_TESTS') != 'ON':
        parser.error('Configure a separate build with -DXNF_BUILD_TESTS=ON first')
    return TestEnvironment(build, cache, gdb, symbols)


class Guest:
    def __init__(self, environment, name, ram, port=None, cpu=None, *, disk_image=None, rtc=None):
        self.environment = environment
        build, cache = environment.build, environment.cache
        self.name = name
        # Start paused so GDB can install probes before any guest code runs.
        # Disable reboot/shutdown to leave fatal state inspectable, and record
        # interrupts/resets even though there is no visible emulator window.
        image = disk_image if disk_image is not None else build / 'xnf.img'
        command = [cache['QEMU_EXECUTABLE'], '-m', str(ram), '-drive',
                   f'format=raw,file={image}', '-display', 'none',
                   '-serial', 'none', '-monitor', 'none', '-qmp', 'stdio', '-S',
                   '-no-reboot', '-no-shutdown', '-d', 'int,cpu_reset',
                   '-D', str(build / f'{name}-qemu.log')]
        if cpu:
            command += ['-cpu', cpu]
        if port:
            command += ['-gdb', f'tcp:127.0.0.1:{port}']
        if rtc:
            command += ['-rtc', rtc]
        self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.PIPE, text=True, creationflags=HIDDEN)
        self.messages = queue.Queue()
        # QMP emits asynchronous events as well as command responses. A reader
        # thread drains stdout while the main test waits or runs a GDB client.
        def receive():
            for line in self.process.stdout:
                self.messages.put(json.loads(line))
        threading.Thread(target=receive, daemon=True).start()
        assert 'QMP' in self.messages.get(timeout=10)
        self.qmp('qmp_capabilities')

    def qmp(self, command, **arguments):
        self.process.stdin.write(json.dumps({'execute': command, 'arguments': arguments}) + '\n')
        self.process.stdin.flush()
        while True:
            message = self.messages.get(timeout=10)
            assert 'error' not in message, message
            # STOP/RESUME and other events are not replies to this command.
            if 'return' in message:
                return message['return']

    def monitor(self, command):
        return self.qmp('human-monitor-command', **{'command-line': command})

    def read(self, address, size, label):
        # pmemsave reads physical RAM, bypassing guest translations. This lets
        # tests inspect absent mappings, frame bitmaps, and VGA independently.
        path = self.environment.build / f'{self.name}-{label}.bin'
        assert not self.monitor(f'pmemsave {address:#x} {size:#x} "{path.as_posix()}"')
        return path.read_bytes()

    def value(self, symbol):
        # The kernel stores native 32-bit x86 words in little-endian order.
        return struct.unpack('<I', self.read(self.environment.symbols[symbol], 4, symbol))[0]

    def close(self):
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait(timeout=5)
        for stream in (self.process.stdin, self.process.stdout, self.process.stderr):
            stream.close()

