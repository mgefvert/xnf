/* XNF ring-3 syscall numbers and the fixed directory-entry wire layout. */
#ifndef XNF_ABI_H
#define XNF_ABI_H

#include "types.h"

enum {
    SYS_WRITE = 1, SYS_EXIT, SYS_READ, SYS_OPEN, SYS_CLOSE, SYS_OPENDIR, SYS_READDIR,
    XNF_IO_MAX = 256,
    XNF_PATH_MAX = 127
};

typedef struct XnfDirEntry {
    char name[13];              /* Lowercase 8.3, including the terminator. */
    uint8_t directory;          /* 1 for a directory, 0 for a regular file. */
} XnfDirEntry;

#endif
