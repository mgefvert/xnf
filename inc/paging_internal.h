/*
 * Internal non-PAE page-table interface for VMM and process address spaces.
 * Changing a translation does not allocate or release the physical frame behind it.
 */

#ifndef XNF_PAGING_INTERNAL_H
#define XNF_PAGING_INTERNAL_H

#include "paging.h"

/* Each directory/table consumes one 4 KiB page of 32-bit entries. */
#define PAGING_TABLE_ENTRIES (PAGE_SIZE / 4u)
#define PAGING_TABLE_SPAN (PAGE_SIZE * PAGING_TABLE_ENTRIES)
#define PAGING_PRESENT 0x001u
#define PAGING_USER 0x004u

/* Seed the supervisor entries of a private, inactive, zeroed directory. */
void paging_copy_kernel_directory(uint32_t *directory);

/* VMM implementation interface, not an allocation API. Caller owns/reserves
   the virtual slot in non-preemptive normal context. Each operation preserves
   IF and masks IRQs only around its PTE edit and TLB invalidation. These
   operations never acquire or release physical ownership. Only dynamic kernel
   pages can be changed. Flags are zero (read-only) or PAGING_WRITABLE.
   CR0.WP enforces read-only mappings even for supervisor writes. */
bool paging_map(uint32_t virtual_address, uint32_t physical_address, uint32_t flags);
bool paging_unmap(uint32_t virtual_address);
bool paging_protect(uint32_t virtual_address, uint32_t flags);

#endif
