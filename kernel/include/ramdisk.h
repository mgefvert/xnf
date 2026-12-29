/* Immutable sparse RAM block device with 512-byte logical sectors. */
#ifndef XNF_RAMDISK_H
#define XNF_RAMDISK_H

#include "helpers.h"

enum { DISK_SECTOR_BYTES = 512 };

typedef struct RamDisk {
    const uint8_t *records;
    uint32_t count;
    uint32_t sectors;
} RamDisk;

bool ramdisk_init(RamDisk *disk, const uint8_t *bytes, uint32_t size);
bool ramdisk_read(const RamDisk *disk, uint32_t sector, uint8_t buffer[DISK_SECTOR_BYTES]);

#endif
