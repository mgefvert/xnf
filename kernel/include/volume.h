/* Named read-only volumes and the boot-lifetime embedded disk. */
#ifndef XNF_VOLUME_H
#define XNF_VOLUME_H

#include "object.h"
#include "fat32.h"

enum {
    FILE_NOT_FOUND = -XNF_ENOENT,
    FILE_IO_ERROR = -XNF_EIO,
    FILE_BAD_DESCRIPTOR = -XNF_EBADF,
    FILE_NO_MEMORY = -XNF_ENOMEM,
    FILE_EXISTS = -XNF_EEXIST,
    FILE_NO_DEVICE = -XNF_ENODEV,
    FILE_INVALID = -XNF_EINVAL,
    FILE_TABLE_FULL = -XNF_EMFILE,
    FILE_NOT_SEEKABLE = -XNF_ESPIPE,
    FILE_OVERFLOW = -XNF_EOVERFLOW,
    FILE_PATH_MAX = XNF_PATH_MAX
};

typedef struct VolumeFile {
    Object *volume;              /* Owned reference on successful open. */
    uint32_t size;
    uint32_t offset;
    union {
        struct {
            uint32_t cluster;
            uint32_t first_cluster;
        };
        uint8_t snapshot[24];    /* An immutable, newline-terminated system file. */
    };
} VolumeFile;

typedef struct VolumeDirectory {
    Object *volume;
    union {
        Fat32Directory cursor;
        struct {
            bool clock;
            uint32_t index;
        } system;
    };
} VolumeDirectory;

bool boot_volume_mount(void);
bool system_volume_mount(void);
int volume_read_name(uint32_t index, XnfVolumeEntry *entry);
/* The immutable payload must outlive the mount and every open file using it. */
int volume_mount_fat32(StringView drive, const uint8_t *bytes, uint32_t size);
int volume_unmount(StringView drive);
int volume_open(StringView path, VolumeFile *file);
int volume_read(VolumeFile *file, uint8_t *buffer, uint32_t size);
int volume_seek(VolumeFile *file, int offset, uint32_t origin);
int volume_opendir(StringView path, VolumeDirectory *directory);
int volume_readdir(VolumeDirectory *directory, XnfDirEntry *entry);

#endif
