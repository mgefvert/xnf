/* Retain the validated BIOS handoff before reclaiming the loader's low pages. */
#include "boot_info.h"
#include "mm.h"

extern uint8_t kernel_start[] __asm__("__kernel_start");
extern uint8_t kernel_end[] __asm__("__kernel_end");

/* Assembly clears .bss after this check, so the retained copies live in .data. */
uint16_t e820_entry_count __attribute__((section(".data")));
uint8_t e820_detection_failed __attribute__((section(".data")));
E820Entry e820_map[E820_MAX_ENTRIES] __attribute__((section(".data")));
uint32_t boot_module_base __attribute__((section(".data")));
uint32_t boot_module_size __attribute__((section(".data")));

void boot_memory_check(const BootInfo *info)
{
    uint64_t module_end = ((uint64_t)info->module_base + info->module_size +
                           PAGE_SIZE - 1u) & ~((uint64_t)PAGE_SIZE - 1u);
    if (info->version != BOOT_INFO_VERSION || !info->module_size ||
        (info->module_base & (PAGE_SIZE - 1u)) ||
        info->module_base < (uint32_t)kernel_end || module_end > 0xffffffffu ||
        !boot_ram_contains(info, (uint32_t)kernel_start, (uint32_t)kernel_end) ||
        !boot_ram_contains(info, info->module_base, (uint32_t)module_end))
        boot_memory_panic();

    e820_entry_count = info->map_count;
    e820_detection_failed = info->map_failed;
    for (uint32_t i = 0; i < info->map_count; ++i)
        e820_map[i] = info->map[i];
    boot_module_base = info->module_base;
    boot_module_size = info->module_size;
}
