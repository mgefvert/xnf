/* Validate FAT32 geometry and walk immutable directory and file chains. */
#include "fat32.h"
#include "volume.h"

enum {
    FAT_MASK = 0x0fffffff,       /* The high four bits of a FAT32 entry are reserved. */
    FAT_RESERVED = 0x0ffffff0,
    FAT_END = 0x0ffffff8,
    DIR_BYTES = 32,
    DIR_LABEL = 0x08,           /* Also set in long-name entries. */
    DIR_DIRECTORY = 0x10
};

static uint32_t le16(const uint8_t *bytes)
{
    return bytes[0] | (uint32_t)bytes[1] << 8;
}

static uint32_t le32(const uint8_t *bytes)
{
    return le16(bytes) | le16(bytes + 2) << 16;
}

static bool data_cluster(const Fat32 *fat, uint32_t cluster)
{
    return cluster >= 2 && cluster - 2 < fat->clusters;
}

bool fat32_mount(Fat32 *fat, const RamDisk *disk)
{
    uint8_t sector[DISK_SECTOR_BYTES];
    if (!ramdisk_read(disk, 0, sector) || le16(sector + 510) != 0xaa55)
        return false;

    uint32_t stride = sector[13], reserved = le16(sector + 14), copies = sector[16];
    uint32_t total = le32(sector + 32), fat_sectors = le32(sector + 36);
    uint32_t flags = le16(sector + 40), root = le32(sector + 44);
    /* FAT32 uses only the 32-bit size fields and has no fixed root table. */
    if (le16(sector + 11) != DISK_SECTOR_BYTES || !stride || stride > 128 || (stride & (stride - 1)) ||
        !reserved || !copies || le16(sector + 17) || le16(sector + 19) || le16(sector + 22) ||
        le16(sector + 42) || total > disk->sectors || reserved >= total ||
        !fat_sectors || fat_sectors > (total - reserved) / copies)
        return false;

    /* Extended flags bit 7 disables mirroring; the low nibble selects the active FAT. */
    uint32_t active = (flags & 0x80) ? flags & 0x0f : 0;
    uint32_t data_start = reserved + copies * fat_sectors;
    uint32_t clusters = (total - data_start) / stride;
    uint32_t entries_per_sector = DISK_SECTOR_BYTES / 4;
    if (active >= copies || clusters < 65525 || clusters + 1 >= FAT_RESERVED ||
        (clusters + 2 + entries_per_sector - 1) / entries_per_sector > fat_sectors)
        return false;

    Fat32 parsed = {*disk, reserved + active * fat_sectors, data_start, stride, clusters, root};
    if (!data_cluster(&parsed, root))
        return false;
    *fat = parsed;
    return true;
}

static uint32_t cluster_sector(const Fat32 *fat, uint32_t cluster)
{
    return fat->data_start + (cluster - 2) * fat->sectors_per_cluster;
}

/* Return zero for end of chain, a data cluster for continuation, or a negative error. */
static int next_cluster(const Fat32 *fat, uint32_t cluster)
{
    uint8_t bytes[DISK_SECTOR_BYTES];
    uint32_t entries = DISK_SECTOR_BYTES / 4;
    if (!ramdisk_read(&fat->disk, fat->fat_start + cluster / entries, bytes))
        return FILE_IO_ERROR;
    uint32_t next = le32(bytes + cluster % entries * 4) & FAT_MASK;
    if (next >= FAT_END)
        return 0;
    return data_cluster(fat, next) ? (int)next : FILE_IO_ERROR;
}

static bool short_name(StringView component, uint8_t name[11])
{
    kmemset(name, ' ', 11);
    uint32_t length = 0, limit = 8;
    for (uint32_t i = 0; i < component.length; ++i) {
        char c = component.data[i];
        if (c == '.' && length && limit == 8 && i + 1 < component.length) {
            length = 8;
            limit = 11;
            continue;
        }
        if (c >= 'a' && c <= 'z')
            c -= 'a' - 'A';
        if (length == limit || !c ||
            ((c < 'A' || c > 'Z') && (c < '0' || c > '9') && !kstrchr("!#$%&'()-@^_`{}~", c)))
            return false;
        name[length++] = (uint8_t)c;
    }
    return length != 0;
}

typedef struct DirectoryEntry {
    uint32_t cluster, size;
    uint8_t attributes;
} DirectoryEntry;

/* Return a live short record, zero at end, or a negative I/O error. */
static int directory_record(const Fat32 *fat, Fat32Directory *cursor, uint8_t record[DIR_BYTES])
{
    uint8_t bytes[DISK_SECTOR_BYTES];
    uint32_t loaded = (uint32_t)-1;
    while (cursor->cluster) {
        if (cursor->offset == fat->sectors_per_cluster * DISK_SECTOR_BYTES) {
            int next = next_cluster(fat, cursor->cluster);
            if (next < 0)
                return next;
            /* A valid directory cannot visit more clusters than the volume has. */
            if (next && cursor->visited + 1 >= fat->clusters)
                return FILE_IO_ERROR;
            cursor->cluster = (uint32_t)next;
            cursor->offset = 0;
            ++cursor->visited;
            continue;
        }
        uint32_t sector = cluster_sector(fat, cursor->cluster) + cursor->offset / DISK_SECTOR_BYTES;
        if (sector != loaded && !ramdisk_read(&fat->disk, sector, bytes))
            return FILE_IO_ERROR;
        loaded = sector;
        const uint8_t *raw = bytes + cursor->offset % DISK_SECTOR_BYTES;
        cursor->offset += DIR_BYTES;
        if (!raw[0]) {
            cursor->cluster = 0;
            return 0;
        }
        if (raw[0] == 0xe5 || (raw[11] & DIR_LABEL))
            continue;
        kmemcpy_checked(record, DIR_BYTES, raw, DIR_BYTES);
        return 1;
    }
    return 0;
}

static int find_entry(const Fat32 *fat, uint32_t cluster, const uint8_t name[11], DirectoryEntry *entry)
{
    Fat32Directory cursor = {.cluster = cluster};
    uint8_t record[DIR_BYTES];
    int result;
    while ((result = directory_record(fat, &cursor, record)) > 0) {
        if (kmemcmp(name, record, 11))
            continue;
        entry->cluster = ((le16(record + 20) << 16) | le16(record + 26)) & FAT_MASK;
        entry->size = le32(record + 28);
        entry->attributes = record[11];
        return 0;
    }
    return result ? result : FILE_NOT_FOUND;
}

static bool file_chain_valid(const Fat32 *fat, uint32_t cluster, uint32_t size)
{
    if (!size)
        return !cluster || data_cluster(fat, cluster);
    uint32_t bytes = fat->sectors_per_cluster * DISK_SECTOR_BYTES;
    uint32_t required = (size - 1) / bytes + 1;
    if (required > fat->clusters || !data_cluster(fat, cluster))
        return false;
    /* Require EOC on exactly the last cluster, rejecting truncation and cycles. */
    while (required > 1) {
        int next = next_cluster(fat, cluster);
        if (next <= 0)
            return false;
        cluster = (uint32_t)next;
        --required;
    }
    return next_cluster(fat, cluster) == 0;
}

static int resolve_entry(const Fat32 *fat, StringView path, DirectoryEntry *entry)
{
    uint32_t directory = fat->root;
    if (!path.length) {
        *entry = (DirectoryEntry){directory, 0, DIR_DIRECTORY};
        return 0;
    }
    uint32_t start = 0;
    for (;;) {
        uint32_t end = start;
        while (end < path.length && path.data[end] != '\\' && path.data[end] != '/')
            ++end;
        uint8_t name[11];
        if (!short_name(string_view(path.data + start, end - start), name))
            return FILE_INVALID;
        int result = find_entry(fat, directory, name, entry);
        if (result < 0)
            return result;
        if (end == path.length)
            return 0;
        if (!(entry->attributes & DIR_DIRECTORY))
            return FILE_NOT_FOUND;
        if (!data_cluster(fat, entry->cluster))
            return FILE_IO_ERROR;
        directory = entry->cluster;
        start = end + 1;
    }
}

int fat32_open(const Fat32 *fat, StringView path, uint32_t *cluster, uint32_t *size)
{
    DirectoryEntry entry;
    int result = resolve_entry(fat, path, &entry);
    if (result < 0)
        return result;
    if (entry.attributes & DIR_DIRECTORY)
        return FILE_INVALID;
    if (!file_chain_valid(fat, entry.cluster, entry.size))
        return FILE_IO_ERROR;
    *cluster = entry.cluster;
    *size = entry.size;
    return 0;
}

int fat32_opendir(const Fat32 *fat, StringView path, Fat32Directory *directory)
{
    DirectoryEntry entry;
    int result = resolve_entry(fat, path, &entry);
    if (result < 0)
        return result;
    if (!(entry.attributes & DIR_DIRECTORY))
        return FILE_INVALID;
    if (!data_cluster(fat, entry.cluster))
        return FILE_IO_ERROR;
    *directory = (Fat32Directory){.cluster = entry.cluster};
    return 0;
}

int fat32_readdir(const Fat32 *fat, Fat32Directory *directory, XnfDirEntry *entry)
{
    uint8_t raw[DIR_BYTES];
    int result;
    while ((result = directory_record(fat, directory, raw)) > 0) {
        if (raw[0] == '.')
            continue;
        XnfDirEntry decoded = {.directory = (raw[11] & DIR_DIRECTORY) != 0};
        uint32_t last = 11, base = 8, length = 0;
        while (last > 8 && raw[last - 1] == ' ')
            --last;
        while (base && raw[base - 1] == ' ')
            --base;
        for (uint32_t i = 0; i < last; ++i) {
            if (i >= base && i < 8)
                continue;
            if (i == 8)
                decoded.name[length++] = '.';
            uint8_t c = raw[i];
            decoded.name[length++] = c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : (char)c;
        }
        uint8_t name[11];
        if (!short_name(string_view(decoded.name, length), name) || kmemcmp(name, raw, 11))
            continue;
        *entry = decoded;
        return 1;
    }
    return result;
}

int fat32_cluster_at(const Fat32 *fat, uint32_t first, uint32_t offset)
{
    uint32_t skip = offset / (fat->sectors_per_cluster * DISK_SECTOR_BYTES);
    while (skip--) {
        int next = next_cluster(fat, first);
        if (next <= 0)
            return FILE_IO_ERROR;
        first = (uint32_t)next;
    }
    return (int)first;
}

int fat32_read(const Fat32 *fat, uint32_t *cluster, uint32_t offset, uint8_t *buffer, uint32_t size)
{
    uint8_t bytes[DISK_SECTOR_BYTES];
    uint32_t cluster_bytes = fat->sectors_per_cluster * DISK_SECTOR_BYTES;
    uint32_t position = offset % cluster_bytes;
    uint32_t current = *cluster;
    for (uint32_t copied = 0; copied < size;) {
        /* The cursor denotes the cluster of the last byte read, or the first on open. */
        if (!position && (offset || copied)) {
            int next = next_cluster(fat, current);
            if (next <= 0)
                return FILE_IO_ERROR;
            current = (uint32_t)next;
        }
        uint32_t within = position % DISK_SECTOR_BYTES;
        uint32_t count = DISK_SECTOR_BYTES - within;
        if (count > size - copied)
            count = size - copied;
        if (!ramdisk_read(&fat->disk, cluster_sector(fat, current) + position / DISK_SECTOR_BYTES, bytes))
            return FILE_IO_ERROR;
        kmemcpy_checked(buffer + copied, size - copied, bytes + within, count);
        copied += count;
        position = (position + count) % cluster_bytes;
    }
    *cluster = current;
    return (int)size;
}
