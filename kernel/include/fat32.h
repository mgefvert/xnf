/* Read-only FAT32 geometry and file lookup over an immutable block device. */
#ifndef XNF_FAT32_H
#define XNF_FAT32_H

#include "ramdisk.h"
#include "xnf_abi.h"

typedef struct Fat32 {
    RamDisk disk;
    uint32_t fat_start, data_start, sectors_per_cluster, clusters, root;
} Fat32;

typedef struct Fat32Directory {
    uint32_t cluster, offset, visited;
} Fat32Directory;

bool fat32_mount(Fat32 *fat, const RamDisk *disk);
int fat32_open(const Fat32 *fat, StringView path, uint32_t *cluster, uint32_t *size);
int fat32_opendir(const Fat32 *fat, StringView path, Fat32Directory *directory);
int fat32_readdir(const Fat32 *fat, Fat32Directory *directory, XnfDirEntry *entry);
/* Read a bounded range of a validated open. The cursor holds the cluster of
   the last byte transferred (or the first cluster before any read). */
int fat32_read(const Fat32 *fat, uint32_t *cluster, uint32_t offset, uint8_t *buffer, uint32_t size);
int fat32_cluster_at(const Fat32 *fat, uint32_t first, uint32_t offset);

#endif
