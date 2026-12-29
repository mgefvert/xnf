/* Named read-only volumes and the boot-lifetime embedded disk. */
#ifndef XNF_VOLUME_H
#define XNF_VOLUME_H

#include "object.h"
#include "fat32.h"

enum {
    FILE_NOT_FOUND = -2,
    FILE_IO_ERROR = -5,
    FILE_BAD_DESCRIPTOR = -9,
    FILE_NO_MEMORY = -12,
    FILE_EXISTS = -17,
    FILE_NO_DEVICE = -19,
    FILE_INVALID = -22,
    FILE_TABLE_FULL = -24,
    FILE_PATH_MAX = XNF_PATH_MAX
};

typedef struct VolumeFile {
    Object *volume;              /* Owned reference on successful open. */
    uint32_t cluster;
    uint32_t size;
    uint32_t offset;
} VolumeFile;

typedef struct VolumeDirectory {
    Object *volume;
    Fat32Directory cursor;
} VolumeDirectory;

bool boot_volume_mount(void);
/* The immutable payload must outlive the mount and every open file using it. */
int volume_mount_fat32(StringView drive, const uint8_t *bytes, uint32_t size);
int volume_unmount(StringView drive);
int volume_open(StringView path, VolumeFile *file);
int volume_read(VolumeFile *file, uint8_t *buffer, uint32_t size);
int volume_opendir(StringView path, VolumeDirectory *directory);
int volume_readdir(VolumeDirectory *directory, XnfDirEntry *entry);

#endif
