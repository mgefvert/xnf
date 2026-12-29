/* Present ordered sparse sector records as a read-only RAM disk. */
#include "ramdisk.h"

enum { RECORD_BYTES = 4 + DISK_SECTOR_BYTES };

static uint32_t sector_number(const uint8_t *bytes)
{
    return bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

bool ramdisk_init(RamDisk *disk, const uint8_t *bytes, uint32_t size)
{
    if (size < 4 || (size - 4) % RECORD_BYTES)
        return false;
    RamDisk parsed = {bytes + 4, (size - 4) / RECORD_BYTES, sector_number(bytes)};
    uint32_t previous = 0;
    for (uint32_t i = 0; i < parsed.count; ++i) {
        uint32_t sector = sector_number(parsed.records + i * RECORD_BYTES);
        if (sector >= parsed.sectors || (i && sector <= previous))
            return false;
        previous = sector;
    }
    *disk = parsed;
    return true;
}

bool ramdisk_read(const RamDisk *disk, uint32_t sector, uint8_t buffer[DISK_SECTOR_BYTES])
{
    if (sector >= disk->sectors)
        return false;
    uint32_t low = 0, high = disk->count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        const uint8_t *record = disk->records + middle * RECORD_BYTES;
        uint32_t index = sector_number(record);
        if (index == sector)
            return kmemcpy_checked(buffer, DISK_SECTOR_BYTES, record + 4, DISK_SECTOR_BYTES);
        if (index < sector)
            low = middle + 1;
        else
            high = middle;
    }
    kmemset(buffer, 0, DISK_SECTOR_BYTES);
    return true;
}
