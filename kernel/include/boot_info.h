/* The versioned register handoff and the on-disk payload layout. */
#ifndef XNF_BOOT_INFO_H
#define XNF_BOOT_INFO_H

#include <stdbool.h>
#include "e820.h"

#define BOOT_INFO_VERSION 1u
#define BOOT_KERNEL_BASE 0x100000u
#define BOOT_MANIFEST_MAGIC 0x31464e58u

typedef struct BootInfo {
    uint32_t version;
    uint32_t module_base;
    uint32_t module_size;
    uint16_t map_count;
    uint8_t map_failed;
    uint8_t reserved;
    E820Entry map[E820_MAX_ENTRIES];
} BootInfo;

typedef struct __attribute__((packed)) BootManifest {
    uint32_t magic;
    uint32_t kernel_base;
    uint64_t kernel_lba;
    uint32_t kernel_size;
    uint32_t kernel_end;
    uint64_t module_lba;
    uint32_t module_size;
} BootManifest;

_Static_assert(__builtin_offsetof(BootInfo, map) == 16, "loader map offset");
_Static_assert(__builtin_offsetof(BootInfo, module_base) == 4 &&
               __builtin_offsetof(BootInfo, module_size) == 8, "loader module offsets");
_Static_assert(sizeof(BootManifest) == 36, "manifest disk layout");

extern uint32_t boot_module_base;
extern uint32_t boot_module_size;

bool boot_ram_contains(const BootInfo *info, uint32_t start, uint32_t end);
void boot_memory_panic(void) __attribute__((noreturn));

#endif
