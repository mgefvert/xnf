/* Translate Newlib's target hooks to the XNF i686 syscall ABI. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include "xnf_abi.h"

/* Newlib's upstream _*_r wrappers copy this value to the caller's _reent. */
#undef errno
int errno;

static int syscall(uint32_t call, uint32_t first, uint32_t second, uint32_t third)
{
    int result;
    __asm__ volatile ("int $0x80" : "=a"(result)
                      : "a"(call), "b"(first), "c"(second), "d"(third)
                      : "cc", "memory");
    return result;
}

static int hook_result(int result)
{
    if (result >= 0)
        return result;
    switch (-result) {
    case XNF_ENOENT: errno = ENOENT; break;
    case XNF_EBADF: errno = EBADF; break;
    case XNF_ENOMEM: errno = ENOMEM; break;
    case XNF_EFAULT: errno = EFAULT; break;
    case XNF_ENODEV: errno = ENODEV; break;
    case XNF_EINVAL: errno = EINVAL; break;
    case XNF_EMFILE: errno = EMFILE; break;
    case XNF_ESPIPE: errno = ESPIPE; break;
    case XNF_ENOSYS: errno = ENOSYS; break;
    case XNF_EOVERFLOW: errno = EOVERFLOW; break;
    default: errno = EIO; break;
    }
    return -1;
}

int _open(const char *path, int flags, ...)
{
    if ((flags & O_ACCMODE) != O_RDONLY || (flags & (O_CREAT | O_TRUNC | O_APPEND))) {
        errno = EROFS;
        return -1;
    }
    return hook_result(syscall(SYS_OPEN, (uint32_t)path, strlen(path), 0));
}

int _close(int fd)
{
    return hook_result(syscall(SYS_CLOSE, fd, 0, 0));
}

int _read(int fd, void *buffer, size_t size)
{
    size_t count = size < XNF_IO_MAX ? size : XNF_IO_MAX;
    return hook_result(syscall(SYS_READ, fd, (uint32_t)buffer, count));
}

int _write(int fd, const void *buffer, size_t size)
{
    if (size > INT_MAX) {
        errno = EINVAL;
        return -1;
    }
    const char *bytes = buffer;
    size_t written = 0;
    do {
        size_t count = size - written;
        if (count > XNF_IO_MAX)
            count = XNF_IO_MAX;
        int result = syscall(SYS_WRITE, fd, (uint32_t)bytes + written, count);
        if (result < 0)
            return written ? (int)written : hook_result(result);
        written += (size_t)result;
        if ((size_t)result < count)
            break;
    } while (written < size);
    return (int)written;
}

_off_t _lseek(int fd, _off_t offset, int origin)
{
    uint32_t whence;
    switch (origin) {
    case SEEK_SET: whence = XNF_SEEK_SET; break;
    case SEEK_CUR: whence = XNF_SEEK_CUR; break;
    case SEEK_END: whence = XNF_SEEK_END; break;
    default: errno = EINVAL; return -1;
    }
    return hook_result(syscall(SYS_SEEK, fd, offset, whence));
}

int _fstat(int fd, struct stat *status)
{
    XnfFileStat stat;
    if (hook_result(syscall(SYS_FSTAT, fd, (uint32_t)&stat, 0)) < 0)
        return -1;
    if (stat.size > LONG_MAX) {
        errno = EOVERFLOW;
        return -1;
    }
    memset(status, 0, sizeof(*status));
    status->st_mode = stat.kind == XNF_FILE_REGULAR ? S_IFREG :
                      (stat.kind == XNF_FILE_DIRECTORY ? S_IFDIR : S_IFCHR);
    status->st_size = (_off_t)stat.size;
    return 0;
}

int _isatty(int fd)
{
    XnfFileStat stat;
    if (hook_result(syscall(SYS_FSTAT, fd, (uint32_t)&stat, 0)) < 0)
        return 0;
    if (stat.kind == XNF_FILE_TERMINAL)
        return 1;
    errno = ENOTTY;
    return 0;
}

void *_sbrk(ptrdiff_t increment)
{
    return (void *)(uint32_t)hook_result(syscall(SYS_SBRK, (uint32_t)increment, 0, 0));
}

int _gettimeofday(struct timeval *value, void *timezone)
{
    (void)timezone;
    _Static_assert(sizeof(time_t) == sizeof(uint64_t), "XNF uses 64-bit UTC seconds");
    uint64_t seconds;
    int result = hook_result(syscall(SYS_TIME, (uint32_t)&seconds, 0, 0));
    if (result == 0 && value) {
        value->tv_sec = (time_t)seconds;
        value->tv_usec = 0;
    }
    return result;
}

void _exit(int status)
{
    syscall(SYS_EXIT, status, 0, 0);
    __builtin_trap();
}
