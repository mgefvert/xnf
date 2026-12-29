/*
 * Guest-side virtual allocation, mapping, rollback, and permission exercises.
 * Includes separate fatal probes; the host runs each expected fault in a fresh guest.
 */

#include "vmm.h"
#include "address_space.h"
#include "kernel_test.h"
#include "paging_internal.h"
#include "pmm.h"
#include "irq.h"
#include "conio.h"

/* Inspected by the disposable QEMU harness, not used by allocator policy. */
volatile uint32_t vmm_test_stage;
volatile uint32_t vmm_test_high_physical;
volatile uint32_t vmm_test_require_high;
volatile uint32_t vmm_test_ticks_during_allocation;
extern volatile uint32_t timer_ticks;
volatile uint32_t vmm_test_fault_address;

static void require(bool condition, const char *reason)
{
    if (!condition) {
        kprintf("VMM test failed: %s\n", reason);
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
}

static uint32_t read_flags(void)
{
    uint32_t flags;
    __asm__ volatile ("pushfl; popl %0" : "=r" (flags));
    return flags;
}

void vmm_self_test(void)
{
    uint32_t original_flags = read_flags();
    uint32_t physical_before = pmm_free_pages();
    uint32_t virtual_before = vmm_free_page_count();
    uint32_t i;
    uint32_t flags;
    uint32_t count;
    uint32_t *a;
    uint32_t *b;
    uint32_t *c;
    volatile uint32_t *alias;
    bool noncontiguous = false;
    uint32_t previous = 0;
    uint32_t ticks_before;
    PagingMapping first;
    PagingMapping second;
    PagingMapping queried;

    clear_screen();
    vmm_test_stage = 1;
    require(vmm_alloc_pages(0) == 0 && vmm_alloc_pages(0xFFFFFFFFu) == 0,
            "invalid allocation sizes");
    require(!vmm_free_pages(0) && !vmm_free_pages((void *)0x10000u) &&
            !vmm_free_pages((void *)KERNEL_VIRTUAL_END), "invalid frees");
    require(!paging_query(0, &queried) &&
            !paging_query(KERNEL_VIRTUAL_END, &queried) &&
            !paging_query(paging_identity_end, 0), "query validation");

    /* 1025 pages cross both page and 4 MiB directory boundaries. */
    a = vmm_alloc_pages(1025);
    b = vmm_alloc_pages(2);
    require(a != 0 && b != 0, "initial allocations");
    require((uint32_t)a == paging_identity_end &&
            (uint32_t)b == (uint32_t)a + 1025u * PAGE_SIZE, "virtual runs");
    require(pmm_free_pages() == physical_before - 1027u &&
            vmm_free_page_count() == virtual_before - 1027u, "allocation counts");
    /* Each 4 KiB page holds 1024 uint32_t values. Distinct word patterns
       across the whole run expose accidental aliases between backing frames. */
    for (i = 0; i < 1025u * 1024u; ++i) {
        require(a[i] == 0, "new page not zeroed");
        a[i] = 0xA55A0000u ^ i;
    }
    for (i = 0; i < 1025u * 1024u; ++i) {
        require(a[i] == (0xA55A0000u ^ i), "pages alias or data changed");
    }
    require(paging_query((uint32_t)a + 123u, &queried) &&
            (queried.physical_address & 4095u) == 123u &&
            queried.flags == PAGING_WRITABLE, "byte translation");
    vmm_test_high_physical = queried.physical_address & ~4095u;
    for (i = 0; i < 1025; ++i) {
        require(paging_query((uint32_t)a + i * PAGE_SIZE, &queried), "missing backing");
        if (i != 0 && queried.physical_address != previous + PAGE_SIZE) {
            noncontiguous = true;
        }
        if (vmm_test_require_high) {
            require(queried.physical_address >= 0x10000000u, "expected high physical backing");
        }
        previous = queried.physical_address;
    }
    if (vmm_test_require_high) {
        require(noncontiguous, "controlled fragmented backing fixture");
    }
    require(!vmm_free_pages(a + 1) && !vmm_free_pages(a + 1024), "interior free");

    vmm_test_stage = 2;
    /* Exercise borrowed mappings without releasing PMM ownership. Restore the
       VMM-owned second frame before freeing either page. IRQs exclude observers. */
    flags = irq_save();
    /* Distinct virtual addresses temporarily alias one physical page; force
       actual loads/stores rather than the compiler assuming independent slots. */
    alias = b;
    require(paging_query((uint32_t)b, &first) &&
            paging_query((uint32_t)b + PAGE_SIZE, &second), "two mappings");
    b[0] = 0x12345678u;
    b[1024] = 0xABCDEF01u;
    count = pmm_free_pages();
    require(!paging_map((uint32_t)b, first.physical_address, PAGING_WRITABLE),
            "replacement accepted");
    require(!paging_map(0, first.physical_address, 0) &&
            !paging_map(0x10000u, first.physical_address, 0) &&
            !paging_map(KERNEL_VIRTUAL_END, first.physical_address, 0) &&
            !paging_map((uint32_t)b + 1u, first.physical_address, 0) &&
            !paging_map((uint32_t)b, first.physical_address + 1u, 0) &&
            !paging_map((uint32_t)b, first.physical_address, 4u) &&
            !paging_map((uint32_t)b, 0, 0), "map validation");
    require(!paging_unmap(0x10000u) && !paging_unmap(KERNEL_VIRTUAL_END) &&
            !paging_protect(0x10000u, 0) && !paging_protect((uint32_t)b, 4u),
            "permanent mappings or flags accepted");
    require(paging_unmap((uint32_t)b + PAGE_SIZE) &&
            !paging_query((uint32_t)b + PAGE_SIZE, &queried) &&
            !paging_unmap((uint32_t)b + PAGE_SIZE) &&
            !paging_protect((uint32_t)b + PAGE_SIZE, 0), "unmap validation");
    require(paging_map((uint32_t)b + PAGE_SIZE, first.physical_address,
                       PAGING_WRITABLE), "borrowed map");
    require(alias[1024] == 0x12345678u, "stale TLB after remap");
    require(paging_protect((uint32_t)b + PAGE_SIZE, 0) &&
            paging_query((uint32_t)b + PAGE_SIZE, &queried) &&
            queried.flags == 0 && alias[1024] == alias[0], "read-only query/read");
    require(paging_protect((uint32_t)b + PAGE_SIZE, PAGING_WRITABLE),
            "restore write permission");
    alias[1024] = 0x98765432u;
    require(alias[0] == 0x98765432u, "borrowed alias");
    require(paging_unmap((uint32_t)b + PAGE_SIZE) &&
            paging_map((uint32_t)b + PAGE_SIZE, second.physical_address,
                       PAGING_WRITABLE), "restore owned mapping");
    require(alias[1024] == 0xABCDEF01u && pmm_free_pages() == count, "mapping owns frames");
    irq_restore(flags);
    require(vmm_free_pages(a) && !vmm_free_pages(a) && vmm_free_pages(b), "release");
    a = vmm_alloc_pages(1025);
    require((uint32_t)a == paging_identity_end, "virtual reuse");
    for (i = 0; i < 1025u * 1024u; ++i) {
        require(a[i] == 0, "reused allocation not zeroed");
    }
    require(vmm_free_pages(a), "reused release");

    vmm_test_stage = 3;
    /* On 128 MiB this must map a large partial run, hit physical exhaustion,
       and roll everything back. On 512 MiB virtual exhaustion comes first. */
    if (physical_before < virtual_before) {
        require(vmm_alloc_pages(physical_before + 1u) == 0, "physical exhaustion");
        require(pmm_free_pages() == physical_before &&
                vmm_free_page_count() == virtual_before, "partial rollback counts");
        for (i = paging_identity_end; i < KERNEL_VIRTUAL_END; i += PAGE_SIZE) {
            require(!paging_query(i, &queried), "partial rollback left mapping");
        }
    }
    count = physical_before < virtual_before ? physical_before : virtual_before;
    /* With IRQs enabled, the large zeroing loop must not suppress timer
       delivery for its whole duration. The host checks this measurement. */
    ticks_before = timer_ticks;
    a = vmm_alloc_pages(count);
    vmm_test_ticks_during_allocation = timer_ticks - ticks_before;
    require(a != 0 && vmm_alloc_pages(1) == 0, "exhaustion or largest allocation");
    require(vmm_free_pages(a), "largest release");

    if (physical_before >= virtual_before) {
        /* Two non-adjacent holes have enough total pages, but no fitting run. */
        a = vmm_alloc_pages(1);
        b = vmm_alloc_pages(1);
        c = vmm_alloc_pages(virtual_before - 2u);
        require(a && b && c && vmm_free_pages(a) && vmm_free_pages(c), "fragment setup");
        require(vmm_alloc_pages(virtual_before - 1u) == 0, "fragmentation ignored");
        require(vmm_free_pages(b), "fragment release");
        a = vmm_alloc_pages(virtual_before);
        require(a != 0 && vmm_free_pages(a), "adjacent holes did not merge");
    }

    vmm_test_stage = 4;
    flags = irq_save();
    a = vmm_alloc_pages(1);
    require(a && (read_flags() & 0x200u) == 0 && vmm_free_pages(a) &&
            (read_flags() & 0x200u) == 0, "disabled IF not preserved");
    irq_restore(flags);
    require((read_flags() & 0x200u) == (original_flags & 0x200u), "enabled IF not preserved");
    require(pmm_free_pages() == physical_before &&
            vmm_free_page_count() == virtual_before, "final counts");
    for (i = paging_identity_end; i < KERNEL_VIRTUAL_END; i += PAGE_SIZE) {
        require(!paging_query(i, &queried), "leaked mapping");
    }
    vmm_test_stage = 5;
    kprintf("VMM tests passed: mapping/reuse/permissions/exhaustion/rollback/IF\n");
}

/* The harness redirects a disposable, fully booted guest here with a fresh
   stack. Returning to an interrupted idle-loop frame would violate its ABI. */
void vmm_test_entry(void)
{
    extern void interrupts_enable_and_halt(void);
    vmm_self_test();
    for (;;) {
        interrupts_enable_and_halt();
    }
}

void vmm_test_high_entry(void)
{
    vmm_test_require_high = 1;
    vmm_test_entry();
}

/* Each fault probe runs in its own disposable guest and must never return. */
void vmm_fault_null(void)
{
    vmm_test_fault_address = 0;
    __asm__ volatile ("movl $1, 0" : : : "memory");
}

void vmm_fault_freed(void)
{
    volatile uint32_t *page = vmm_alloc_pages(1);
    require(page != 0, "fault allocation");
    *page = 123;
    vmm_test_fault_address = (uint32_t)page;
    require(vmm_free_pages((void *)page), "fault free");
    *page = 456;
}

void vmm_fault_readonly(void)
{
    volatile uint32_t *page = vmm_alloc_pages(1);
    require(page != 0, "read-only allocation");
    *page = 123; /* Populate the writable TLB entry before revoking permission. */
    vmm_test_fault_address = (uint32_t)page;
    require(paging_protect((uint32_t)page, 0), "fault protect");
    *page = 456;
}

void vmm_fault_boundary(void)
{
    vmm_test_fault_address = KERNEL_VIRTUAL_END;
    *(volatile uint32_t *)KERNEL_VIRTUAL_END = 1;
}

/* Guests stay in ring 0 while testing actual translations under each CR3. */
static void use_directory(uint32_t physical)
{
    __asm__ volatile ("mov %0, %%cr3" : : "r" (physical) : "memory");
}

static void check_user_tables(const ProcessAddressSpace *space)
{
    uint32_t user_index = KERNEL_VIRTUAL_END / PAGING_TABLE_SPAN;
    /* Only the bootstrap directory is a known static identity mapping. */
    const uint32_t *kernel = (const uint32_t *)paging_directory_physical;
    const uint32_t *table = space->directory + PAGING_TABLE_ENTRIES;
    PagingMapping mapping;
    require(paging_query((uint32_t)space->directory, &mapping) &&
            space->directory_physical == mapping.physical_address, "process CR3");
    require(paging_query((uint32_t)table, &mapping) &&
            space->directory[user_index] ==
                (mapping.physical_address | PAGING_PRESENT | PAGING_WRITABLE | PAGING_USER),
            "user PDE permissions");
    for (uint32_t i = 0; i < PAGING_TABLE_ENTRIES; ++i) {
        if (i < user_index)
            require(space->directory[i] == (kernel[i] & ~0x20u), "shared supervisor PDE");
        if (i > user_index)
            require(space->directory[i] == 0, "unexpected user PDE");
        if (i > 0 && i < PAGING_TABLE_ENTRIES - 1u)
            require(table[i] == 0, "unexpected user PTE");
    }
    require((table[0] & (PAGE_SIZE - 1u)) == (PAGING_PRESENT | PAGING_USER) &&
            (table[PAGING_TABLE_ENTRIES - 1u] & (PAGE_SIZE - 1u)) ==
                (PAGING_PRESENT | PAGING_WRITABLE | PAGING_USER), "text and stack PTE permissions");
}

void address_space_test_entry(void)
{
    extern void interrupts_enable_and_halt(void);
    const ProcessImage *image = &builtin_hello_image;
    ProcessAddressSpace a = {0}, b = {0};
    const uint32_t physical = pmm_free_pages();
    const uint32_t virtual_pages = vmm_free_page_count();
    ProcessImage invalid = *image;
    invalid.text_size = 0xFFFFFFFFu;
    require(!address_space_create(&a, &invalid) && !a.directory, "overflowing image accepted");

    /* Leave three physical frames for a four-page load. VMM must unwind the
       partially backed allocation and keep the output descriptor untouched. */
    void *pressure = vmm_alloc_pages(physical - 3u);
    uint32_t under_pressure = vmm_free_page_count();
    require(pressure && pmm_free_pages() == 3u, "process pressure fixture");
    require(!address_space_create(&a, image) && !a.directory && !a.directory_physical &&
            !a.entry && !a.stack_top && pmm_free_pages() == 3u &&
            vmm_free_page_count() == under_pressure, "process rollback");
    require(vmm_free_pages(pressure), "release process pressure");
    require(address_space_create(&a, image) && address_space_create(&b, image),
            "start two address spaces after rollback");
    require(!address_space_create(&a, image) && a.directory_physical != b.directory_physical &&
            a.entry == image->entry && b.entry == a.entry && b.stack_top == a.stack_top,
            "independent process descriptors");
    check_user_tables(&a);
    check_user_tables(&b);
    const uint32_t *a_table = a.directory + PAGING_TABLE_ENTRIES;
    const uint32_t *b_table = b.directory + PAGING_TABLE_ENTRIES;
    require(a.directory[KERNEL_VIRTUAL_END / PAGING_TABLE_SPAN] !=
            b.directory[KERNEL_VIRTUAL_END / PAGING_TABLE_SPAN] && a_table[0] != b_table[0],
            "process table or text frames shared");

    /* The alias table and first heap page fit, but backing the second fails. */
    pressure = vmm_alloc_pages(pmm_free_pages() - 2u);
    under_pressure = vmm_free_page_count();
    uint32_t previous = 0;
    require(pressure && !address_space_adjust_break(&a, 2 * PAGE_SIZE, &previous) &&
            !previous && a.heap_break == a.heap_base && !a.heap_aliases &&
            !address_space_user_access(&a, a.heap_base, 1, true) &&
            pmm_free_pages() == 2u && vmm_free_page_count() == under_pressure,
            "process heap rollback");
    require(vmm_free_pages(pressure), "release heap pressure");
    require(address_space_adjust_break(&a, PAGE_SIZE, &previous) && previous == a.heap_base &&
            address_space_adjust_break(&b, PAGE_SIZE, &previous) && previous == b.heap_base,
            "process heap growth");

    /* A late VMM allocation is visible through the shared kernel tables. */
    volatile uint32_t *shared = vmm_alloc_pages(1);
    require(shared != 0, "shared kernel allocation");
    volatile uint32_t *stack = (uint32_t *)(a.stack_top - PAGE_SIZE);
    volatile uint32_t *heap = (uint32_t *)a.heap_base;
    const volatile uint8_t *text = (const uint8_t *)image->text_address;
    uint32_t flags = irq_save();
    use_directory(a.directory_physical);
    for (uint32_t i = 0; i < image->text_size; ++i)
        require(text[i] == image->text_bytes[i], "hello payload");
    require(text[image->text_size] == 0 && *stack == 0 && !address_space_destroy(&a),
            "zero fill or active teardown");
    *stack = 0x11223344u;
    require(*heap == 0, "new heap is not zeroed");
    *heap = 0xDEADBEEFu;
    *shared = 0x55AA55AAu;
    use_directory(b.directory_physical);
    require(*heap == 0 && *stack == 0 && *shared == 0x55AA55AAu,
            "heap or stack alias or missing kernel mapping");
    *stack = 0xAABBCCDDu;
    use_directory(a.directory_physical);
    require(*heap == 0xDEADBEEFu && *stack == 0x11223344u, "stale TLB or aliased user page");
    use_directory(paging_directory_physical);
    irq_restore(flags);
    require(vmm_free_pages((void *)shared) && address_space_destroy(&a) &&
            address_space_destroy(&b) && !address_space_destroy(&a) &&
            pmm_free_pages() == physical && vmm_free_page_count() == virtual_pages,
            "process teardown counts");
    kprintf("VMM tests passed: process permissions/isolation/rollback\n");
    vmm_test_stage = 5;
    for (;;) interrupts_enable_and_halt();
}

static void address_space_fault(bool text)
{
    ProcessAddressSpace space = {0};
    require(address_space_create(&space, &builtin_hello_image), "fault process allocation");
    (void)irq_save();
    vmm_test_fault_address = text ? builtin_hello_image.text_address : space.stack_top - 2u * PAGE_SIZE;
    use_directory(space.directory_physical);
    *(volatile uint8_t *)vmm_test_fault_address = 1;
    require(false, "process protection write succeeded");
}

void address_space_fault_text(void) { address_space_fault(true); }
void address_space_fault_guard(void) { address_space_fault(false); }
