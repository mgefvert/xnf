/* XNF ring-3 syscall numbers and the fixed directory-entry wire layout. */
#ifndef XNF_ABI_H
#define XNF_ABI_H

#include "types.h"

enum {
    SYS_WRITE = 1, SYS_EXIT, SYS_READ, SYS_OPEN, SYS_CLOSE, SYS_OPENDIR, SYS_READDIR,
    SYS_SBRK, SYS_FSTAT, SYS_SEEK, SYS_RUN, SYS_TIME, SYS_READVOL,
    XNF_IO_MAX = 256,
    XNF_PATH_MAX = 127,
    XNF_VOLUME_NAME_MAX = 119
};

/* Syscalls return the negative of these values on failure. */
enum {
    XNF_ENOENT = 2, XNF_EIO = 5, XNF_ENOEXEC = 8, XNF_EBADF = 9, XNF_ENOMEM = 12, XNF_EFAULT = 14,
    XNF_EEXIST = 17, XNF_ENODEV = 19, XNF_EINVAL = 22, XNF_EMFILE = 24,
    XNF_ESPIPE = 29, XNF_ENOSYS = 38, XNF_EOVERFLOW = 75
};

typedef struct XnfDirEntry {
    char name[13];              /* Lowercase 8.3, including the terminator. */
    uint8_t directory;          /* 1 for a directory, 0 for a regular file. */
} XnfDirEntry;

typedef struct XnfVolumeEntry {
    char name[XNF_VOLUME_NAME_MAX + 1];
} XnfVolumeEntry;

enum {
    XNF_FILE_REGULAR = 1, XNF_FILE_DIRECTORY, XNF_FILE_TERMINAL,
    XNF_SEEK_SET = 0, XNF_SEEK_CUR, XNF_SEEK_END
};

typedef struct XnfFileStat {
    uint32_t kind;
    uint32_t size;
} XnfFileStat;

#endif
