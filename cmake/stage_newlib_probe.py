"""Compile the selected upstream Newlib sources as an i686 COFF archive."""

import hashlib
import subprocess
import sys
import tarfile
from pathlib import Path

RELEASE = 'newlib-4.5.0.20241231'
SHA256 = '33f12605e0054965996c25c1382b3e463b0af91799001f5bb8c0630f2ec8c852'
SOURCES = {
    'errno': ('errno',),
    'reent': ('closer', 'fstatr', 'gettimeofdayr', 'impure', 'isattyr', 'lseekr', 'openr', 'readr',
              'sbrkr', 'writer'),
    'stdio': ('fclose', 'feof', 'ferror', 'fflush', 'findfp', 'flags', 'fopen', 'fread',
              'fseek', 'fseeko', 'fwalk', 'makebuf', 'refill', 'stdio'),
    'stdlib': ('itoa', 'malloc', 'mlock', 'utoa'),
    'string': ('memchr', 'memcmp', 'memcpy', 'memmove', 'memset', 'strlen'),
    'syscalls': ('syssbrk', 'syswrite'),
    'time': ('gmtime_r', 'time'),
}
NANO_ALLOCATOR = ('MALLOC', 'FREE', 'REALLOC', 'CALLOC')


def stage(archive, output):
    with archive.open('rb') as source:
        if hashlib.sha256(source.read()).hexdigest() != SHA256:
            raise ValueError(f'{archive}: expected the official {RELEASE}.tar.gz')
        source.seek(0)
        with tarfile.open(fileobj=source, mode='r:gz') as release:
            prefix = f'{RELEASE}/newlib/libc/'
            sources = {f'{group}/{name}.c' for group, names in SOURCES.items() for name in names}
            sources.add('stdlib/nano-mallocr.c')
            wanted = {prefix + name for name in sources}
            wanted.add(f'{RELEASE}/COPYING.NEWLIB')
            for member in release:
                local = member.name.removeprefix(prefix)
                if member.name not in wanted:
                    if not (member.name.startswith(prefix) and local.endswith('.h') and
                            local.split('/')[0] in {'include', 'locale', 'ctype', *SOURCES}):
                        continue
                if not member.isfile():
                    raise ValueError(f'{member.name}: expected a regular file')
                destination = output / ('COPYING.NEWLIB' if member.name.endswith('/COPYING.NEWLIB') else local)
                destination.parent.mkdir(parents=True, exist_ok=True)
                with release.extractfile(member) as contents:
                    destination.write_bytes(contents.read())


def build(archive, output, compiler, archiver, config, flags):
    stage(archive, output)
    flags = [flag for flag in flags if flag not in ('-Wall', '-Wextra', '-Werror')]
    compile = [compiler, *flags, '-Os', '-D_LIBC', '-D__SINGLE_THREAD__',
               '-U_WIN32', '-U__WIN32', '-U__WIN32__', '-U__MINGW32__', '-U__MINGW64__',
               '-I', str(config), '-isystem', str(output / 'include')]
    objects = []
    for group, names in SOURCES.items():
        for name in names:
            obj = output / f'{name}.obj'
            subprocess.run([*compile, '-c', str(output / group / f'{name}.c'), '-o', str(obj)], check=True)
            objects.append(obj)
    for name in NANO_ALLOCATOR:
        obj = output / f'nano-{name.lower()}.obj'
        subprocess.run([*compile, f'-DDEFINE_{name}', '-c', str(output / 'stdlib/nano-mallocr.c'),
                        '-o', str(obj)], check=True)
        objects.append(obj)
    library = output / 'libnewlib_probe.a'
    library.unlink(missing_ok=True)
    subprocess.run([archiver, 'rcs', str(library), *map(str, objects)], check=True)


if __name__ == '__main__':
    try:
        _, archive, output, compiler, archiver, config, *flags = sys.argv
        build(Path(archive), Path(output), compiler, archiver, Path(config), flags)
    except (OSError, ValueError, tarfile.TarError, subprocess.CalledProcessError) as error:
        raise SystemExit(str(error)) from error
