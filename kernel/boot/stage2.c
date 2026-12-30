/* Check the disk manifest and complete destinations before the loader writes RAM. */
#include "boot_info.h"
#include "mm.h"

void stage2_validate(const BootManifest *manifest, BootInfo *info)
{
    uint64_t kernel_sectors = ((uint64_t)manifest->kernel_size + 511u) >> 9;
    uint64_t end = ((uint64_t)manifest->kernel_end + manifest->module_size +
                    PAGE_SIZE - 1u) & ~((uint64_t)PAGE_SIZE - 1u);

    if (manifest->magic != BOOT_MANIFEST_MAGIC ||
        manifest->kernel_base != BOOT_KERNEL_BASE || !manifest->kernel_size || !manifest->module_size ||
        manifest->kernel_end <= BOOT_KERNEL_BASE ||
        manifest->kernel_size > manifest->kernel_end - BOOT_KERNEL_BASE ||
        (manifest->kernel_end & (PAGE_SIZE - 1u)) || end > 0xffffffffu ||
        manifest->kernel_lba != 17 || manifest->module_lba != 17 + kernel_sectors ||
        !boot_ram_contains(info, BOOT_KERNEL_BASE, (uint32_t)end))
        boot_memory_panic();

    info->version = BOOT_INFO_VERSION;
    info->module_base = manifest->kernel_end;
    info->module_size = manifest->module_size;
}
