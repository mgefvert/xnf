/* Validate early physical destinations without using .bss or runtime services. */
#include "boot_info.h"

void boot_memory_panic(void)
{
    const char *message = "Boot memory panic: kernel or module extent is not usable RAM";
    volatile uint16_t *screen = (volatile uint16_t *)0xB8000u;
    while (*message)
        *screen++ = 0x0700u | (uint8_t)*message++;
    for (;;)
        __asm__ volatile ("cli; hlt");
}

bool boot_ram_contains(const BootInfo *info, uint32_t start, uint32_t end)
{
    if (info->map_failed || !info->map_count ||
        info->map_count > E820_MAX_ENTRIES || end <= start)
        return false;

    /* An enabled reserved overlap wins over any usable record. Reject
       overflow before using the exclusive ends in the coverage pass. */
    for (uint32_t i = 0; i < info->map_count; ++i) {
        const E820Entry *entry = &info->map[i];
        if (!(entry->attributes & 1u) || !entry->length)
            continue;
        if (entry->length > ~(uint64_t)0 - entry->base_address ||
            (entry->type != 1 && entry->base_address < end &&
             entry->base_address + entry->length > start))
            return false;
    }

    /* Extend the covered prefix through unordered and adjacent records.
       A failure to advance proves there is a hole in usable RAM. */
    uint64_t covered = start;
    while (covered < end) {
        uint64_t next = covered;
        for (uint32_t i = 0; i < info->map_count; ++i) {
            const E820Entry *entry = &info->map[i];
            if ((entry->attributes & 1u) && entry->type == 1 &&
                entry->base_address <= covered &&
                entry->base_address + entry->length > next)
                next = entry->base_address + entry->length;
        }
        if (next == covered)
            return false;
        covered = next;
    }
    return true;
}
