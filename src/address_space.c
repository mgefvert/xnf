/*
 * Construct an inactive i686 process directory from page-aligned segments.
 * User translations borrow frames from owned supervisor VMM allocations.
 */
#include "address_space.h"
#include "helpers.h"
#include "paging_internal.h"
#include "panic.h"
#include "preempt.h"
#include "vmm.h"

/* The first user table holds program segments, a guard, and one stack page. */
#define USER_DIRECTORY_INDEX (KERNEL_VIRTUAL_END / PAGING_TABLE_SPAN)
#define USER_STACK_TOP (KERNEL_VIRTUAL_END + PAGING_TABLE_SPAN)
#define USER_STACK_SLOT (PAGING_TABLE_ENTRIES - 1u)
#define USER_GUARD_ADDRESS (USER_STACK_TOP - 2u * PAGE_SIZE)

static uint32_t physical_page(const void *alias)
{
    PagingMapping mapping;
    if (!paging_query((uint32_t)alias, &mapping))
        kernel_panic("Address space", "missing supervisor alias");
    return mapping.physical_address;
}

bool address_space_create(ProcessAddressSpace *space, const ProcessImage *image)
{
    if (!image)
        return false;
    ProcessSegment segment = process_text_segment(image);
    ProcessLoadImage load = {image->entry, &segment, 1};
    return address_space_load(space, &load);
}

static uint32_t segment_pages(const ProcessSegment *segment)
{
    return (segment->memory_size + PAGE_SIZE - 1u) / PAGE_SIZE;
}

bool address_space_load(ProcessAddressSpace *space, const ProcessLoadImage *image)
{
    if (!space || space->directory || !image || !image->segments || !image->count)
        return false;
    uint32_t pages = 0;
    uint32_t heap_base = KERNEL_VIRTUAL_END;
    bool entry_mapped = false;
    for (uint32_t i = 0; i < image->count; ++i) {
        const ProcessSegment *segment = &image->segments[i];
        if (segment->address < KERNEL_VIRTUAL_END || segment->address >= USER_GUARD_ADDRESS ||
            segment->address % PAGE_SIZE || !segment->memory_size ||
            segment->memory_size > USER_GUARD_ADDRESS - segment->address ||
            segment->file_size > segment->memory_size || (segment->file_size && !segment->bytes))
            return false;
        uint32_t end = segment->address + segment_pages(segment) * PAGE_SIZE;
        if (end > heap_base)
            heap_base = end;
        for (uint32_t j = 0; j < i; ++j) {
            const ProcessSegment *other = &image->segments[j];
            if (segment->address < other->address + segment_pages(other) * PAGE_SIZE &&
                other->address < end)
                return false;
        }
        pages += segment_pages(segment);
        if (!segment->writable && image->entry >= segment->address &&
            image->entry - segment->address < segment->file_size)
            entry_mapped = true;
    }
    if (!entry_mapped)
        return false;

    uint32_t *directory = vmm_alloc_pages(3u + pages);
    if (!directory)
        return false;

    /* VMM zeroes the backing pages, including uninitialized program data. */
    uint32_t *table = directory + PAGING_TABLE_ENTRIES;
    uint32_t *stack = table + PAGING_TABLE_ENTRIES;
    uint32_t *backing = stack + PAGING_TABLE_ENTRIES;
    for (uint32_t i = 0; i < image->count; ++i) {
        const ProcessSegment *segment = &image->segments[i];
        uint32_t count = segment_pages(segment);
        if (segment->file_size)
            kmemcpy_checked(backing, count * PAGE_SIZE, segment->bytes, segment->file_size);
        uint32_t slot = (segment->address - KERNEL_VIRTUAL_END) / PAGE_SIZE;
        uint32_t flags = PAGING_PRESENT | PAGING_USER | (segment->writable ? PAGING_WRITABLE : 0);
        for (uint32_t page = 0; page < count; ++page)
            table[slot + page] = physical_page(backing + page * PAGING_TABLE_ENTRIES) | flags;
        backing += count * PAGING_TABLE_ENTRIES;
    }
    table[USER_STACK_SLOT] = physical_page(stack) | PAGING_PRESENT | PAGING_WRITABLE | PAGING_USER;

    /* User access must be set at both levels. The shared kernel PDEs keep it
       clear, and the guard PTE and unused entries stay zero. */
    paging_copy_kernel_directory(directory);
    directory[USER_DIRECTORY_INDEX] = physical_page(table) |
                                      PAGING_PRESENT | PAGING_WRITABLE | PAGING_USER;
    *space = (ProcessAddressSpace){
        .directory_physical = physical_page(directory),
        .entry = image->entry,
        .stack_top = USER_STACK_TOP,
        .directory = directory,
        .heap_base = heap_base,
        .heap_break = heap_base
    };
    return true;
}

static uint32_t heap_pages(const ProcessAddressSpace *space, uint32_t limit)
{
    return (limit - space->heap_base + PAGE_SIZE - 1u) / PAGE_SIZE;
}

static void release_heap_pages(ProcessAddressSpace *space, uint32_t first, uint32_t end)
{
    uint32_t *table = space->directory + PAGING_TABLE_ENTRIES;
    for (uint32_t i = first; i < end; ++i) {
        uint32_t address = space->heap_base + i * PAGE_SIZE;
        table[(address - KERNEL_VIRTUAL_END) / PAGE_SIZE] = 0;
        /* Drop the user alias before its frame can be reused by VMM. */
        __asm__ volatile ("invlpg (%0)" : : "r"(address) : "memory");
        if (!vmm_free_pages(space->heap_aliases[i]))
            kernel_panic("Address space", "lost heap backing");
        space->heap_aliases[i] = 0;
    }
}

static bool grow_heap(ProcessAddressSpace *space, uint32_t first, uint32_t end)
{
    if (!space->heap_aliases) {
        space->heap_aliases = vmm_alloc_pages(1);
        if (!space->heap_aliases)
            return false;
    }

    uint32_t *table = space->directory + PAGING_TABLE_ENTRIES;
    for (uint32_t i = first; i < end; ++i) {
        void *alias = vmm_alloc_pages(1);
        if (!alias) {
            release_heap_pages(space, first, i);
            return false;
        }
        space->heap_aliases[i] = alias;
        uint32_t slot = (space->heap_base - KERNEL_VIRTUAL_END) / PAGE_SIZE + i;
        table[slot] = physical_page(alias) | PAGING_PRESENT | PAGING_WRITABLE | PAGING_USER;
    }
    return true;
}

static void release_heap_aliases(ProcessAddressSpace *space)
{
    if (space->heap_aliases && !vmm_free_pages(space->heap_aliases))
        kernel_panic("Address space", "lost heap aliases");
    space->heap_aliases = 0;
}

bool address_space_adjust_break(ProcessAddressSpace *space, int increment, uint32_t *previous)
{
    uint32_t old = space->heap_break;
    uint32_t magnitude = increment < 0 ? 0u - (uint32_t)increment : (uint32_t)increment;
    if (magnitude > (increment < 0 ? old - space->heap_base : USER_GUARD_ADDRESS - old))
        return false;

    uint32_t next = increment < 0 ? old - magnitude : old + magnitude;
    uint32_t mapped = heap_pages(space, old), needed = heap_pages(space, next);
    preempt_disable();
    bool ok = needed <= mapped || grow_heap(space, mapped, needed);
    if (needed < mapped)
        release_heap_pages(space, needed, mapped);
    if ((!ok && !mapped) || !needed)
        release_heap_aliases(space);
    if (ok) {
        space->heap_break = next;
        *previous = old;
    }
    preempt_enable();
    return ok;
}

bool address_space_user_access(const ProcessAddressSpace *space, uint32_t address, uint32_t size,
                               bool writable)
{
    const uint32_t required = PAGING_PRESENT | PAGING_USER | (writable ? PAGING_WRITABLE : 0);
    if (!space || !space->directory)
        return false;
    if (!size)
        return true;
    /* Check by subtraction before deriving the last page, including ranges
       that would wrap through zero if added in 32-bit arithmetic. */
    if (address < KERNEL_VIRTUAL_END || address >= USER_STACK_TOP ||
        size > USER_STACK_TOP - address ||
        (space->directory[USER_DIRECTORY_INDEX] & required) != required)
        return false;

    const uint32_t *table = space->directory + PAGING_TABLE_ENTRIES;
    uint32_t first = (address - KERNEL_VIRTUAL_END) / PAGE_SIZE;
    uint32_t last = (address - KERNEL_VIRTUAL_END + size - 1u) / PAGE_SIZE;
    for (uint32_t page = first; page <= last; ++page) {
        if ((table[page] & required) != required)
            return false;
    }
    return true;
}

bool address_space_destroy(ProcessAddressSpace *space)
{
    if (!space || !space->directory)
        return false;

    uint32_t current_directory;
    __asm__ volatile ("mov %%cr3, %0" : "=r" (current_directory) : : "memory");
    if ((current_directory & ~(PAGE_SIZE - 1u)) == space->directory_physical)
        return false;

    /* Detach the private table before returning its borrowed frames to VMM.
       The next CR3 load flushes prior translations on this CPU. */
    space->directory[USER_DIRECTORY_INDEX] = 0;
    release_heap_pages(space, 0, heap_pages(space, space->heap_break));
    release_heap_aliases(space);
    if (!vmm_free_pages(space->directory))
        kernel_panic("Address space", "lost backing allocation");
    *space = (ProcessAddressSpace){0};
    return true;
}
