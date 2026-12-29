/*
 * Disposable guest exercises for context switches and thread stack lifetime.
 */
#include "types.h"
#include "conio.h"
#include "scheduler.h"
#include "irq.h"
#include "vmm.h"
#include "pmm.h"
#include "process.h"
#include "kheap.h"
#include "kernel_test.h"

volatile uint32_t scheduler_test_stage;
volatile uint32_t scheduler_test_error;
volatile uint32_t scheduler_test_counts[2];
volatile uint32_t scheduler_test_stacks[2];
static uint32_t cooperative;
extern volatile uint32_t timer_ticks;

/* Keep distinctive general-register values live across a software yield and
   through arbitrary timer interrupts. Also check that IRETD preserves IF/DF. */
static uint32_t check_registers(uint32_t yield, uint32_t salt)
{
    uint32_t bad = 0, before, after;
    __asm__ volatile (
        "movl $0x12345678, %%eax\n\t"
        "movl $0x23456789, %%ebx\n\t"
        "movl $0x3456789a, %%ecx\n\t"
        "movl $0x456789ab, %%edx\n\t"
        "movl $0x56789abc, %%esi\n\t"
        "movl $0x6789abcd, %%edi\n\t"
        /* Each thread uses distinct canaries, so restoring another thread's
           registers cannot accidentally pass this check. */
        "addl %[salt], %%eax\n\t"
        "addl %[salt], %%ebx\n\t"
        "addl %[salt], %%ecx\n\t"
        "addl %[salt], %%edx\n\t"
        "addl %[salt], %%esi\n\t"
        "addl %[salt], %%edi\n\t"
        /* IRETD must restore DF even though interrupt entry clears it for C.
           Clear it again before leaving this block to obey the C ABI. */
        "std\n\t"
        "pushfl\n\t"
        "popl %[before]\n\t"
        "cmpl $0, %[yield]\n\t"
        "je 1f\n\t"
        "int $0x30\n\t"
        "1: pushfl\n\t"
        "popl %[after]\n\t"
        "cld\n\t"
        "subl %[salt], %%eax\n\t"
        "subl %[salt], %%ebx\n\t"
        "subl %[salt], %%ecx\n\t"
        "subl %[salt], %%edx\n\t"
        "subl %[salt], %%esi\n\t"
        "subl %[salt], %%edi\n\t"
        "cmpl $0x12345678, %%eax\n\t"
        "jne 2f\n\t"
        "cmpl $0x23456789, %%ebx\n\t"
        "jne 2f\n\t"
        "cmpl $0x3456789a, %%ecx\n\t"
        "jne 2f\n\t"
        "cmpl $0x456789ab, %%edx\n\t"
        "jne 2f\n\t"
        "cmpl $0x56789abc, %%esi\n\t"
        "jne 2f\n\t"
        "cmpl $0x6789abcd, %%edi\n\t"
        "je 3f\n\t"
        "2: movl $1, %[bad]\n\t"
        "3:"
        : [bad] "+m" (bad), [before] "=m" (before), [after] "=m" (after)
        : [yield] "m" (yield), [salt] "m" (salt)
        : "eax", "ebx", "ecx", "edx", "esi", "edi", "cc", "memory");
    return bad | ((before ^ after) & 0x600u) | ((before & 0x400u) ? 0u : 1u);
}

static void worker(uint32_t index)
{
    volatile uint32_t cookie = 0xabc00000u + index;
    scheduler_test_stacks[index] = (uint32_t)&cookie;
    for (;;) {
        if (cookie != 0xabc00000u + index || check_registers(cooperative, index + 1u))
            scheduler_test_error = index + 1u;
        ++scheduler_test_counts[index];
    }
}

static void first(void) { worker(0); }
static void second(void) { worker(1); }

/* GDB enters these with a fresh bootstrap stack after ordinary boot. */
void scheduler_test_cooperative(void)
{
    uint32_t free_before;
    (void)irq_save();
    cooperative = 1;
    free_before = vmm_free_page_count();
    if (scheduler_start(0, second) || scheduler_start(first, 0) ||
        vmm_free_page_count() != free_before) scheduler_test_error = 11;
    if (!scheduler_start(first, second)) scheduler_test_error = 10;
    {
        uint32_t flags;
        __asm__ volatile ("pushfl; popl %0" : "=r" (flags));
        if (flags & 0x200u) scheduler_test_error = 13;
    }
    if (scheduler_start(first, second) || vmm_free_page_count() != free_before - 8u)
        scheduler_test_error = 12;
    while (!scheduler_test_error &&
           (scheduler_test_counts[0] < 1000 || scheduler_test_counts[1] < 1000))
        scheduler_yield();
    scheduler_test_stage = 1;
    for (;;) __asm__ volatile ("cli; hlt");
}

void scheduler_test_preemptive(void)
{
    uint32_t initial_ticks;
    (void)irq_save();
    cooperative = 0;
    /* New frames inherit enabled IF. Scheduler setup masks IRQs internally. */
    __asm__ volatile ("sti" : : : "memory");
    if (!scheduler_start(first, second)) scheduler_test_error = 10;
    {
        uint32_t flags;
        __asm__ volatile ("pushfl; popl %0" : "=r" (flags));
        if (!(flags & 0x200u)) scheduler_test_error = 13;
    }
    initial_ticks = timer_ticks;
    while (!scheduler_test_error &&
           (!scheduler_test_counts[0] || !scheduler_test_counts[1] ||
            (uint32_t)(timer_ticks - initial_ticks) < 12u)) { }
    scheduler_test_stage = 2;
    for (;;) { }
}

/* Force rollback after allocating an initial worker stack, during address
   space setup, and after partially populating a Process's FileTable. */
void scheduler_test_failure(void)
{
    uint32_t retained[10] = {0}, retained_count = 0, virtual_before;
    (void)irq_save();
    while (pmm_free_pages() > 7u) {
        uint32_t page = pmm_alloc_page();
        if (!page) { scheduler_test_error = 20; break; }
        if (retained_count < 10u) retained[retained_count++] = page;
    }
    virtual_before = vmm_free_page_count();
    if (retained_count != 10u || pmm_free_pages() != 7u || scheduler_start(first, second) ||
        pmm_free_pages() != 7u || vmm_free_page_count() != virtual_before)
        scheduler_test_error = 21;
    if (!pmm_free_page(retained[0]) || !scheduler_start(first, second) ||
        pmm_free_pages() != 0 || vmm_free_page_count() != virtual_before - 8u)
        scheduler_test_error = 22;
    if (scheduler_create(first) || pmm_free_pages() != 0 ||
        vmm_free_page_count() != virtual_before - 8u)
        scheduler_test_error = 23;

    /* Give the heap one page. After three headers, leave 96 bytes for the
       48-byte Process allocation, a split header, and one 32-byte open file. */
    if (!pmm_free_page(retained[9]))
        scheduler_test_error = 24;
    void *heap_pressure = kmalloc(PAGE_SIZE - 9u * KHEAP_ALIGNMENT);
    if (!heap_pressure || pmm_free_pages() != 0 || kheap_allocated_pages() != 1u)
        scheduler_test_error = 24;
    for (uint32_t i = 1; i < 8u; ++i) {
        if (!pmm_free_page(retained[i]))
            scheduler_test_error = 24;
    }
    if (pmm_free_pages() != 7u || start_process(&hello_test_image) ||
        pmm_free_pages() != 7u || vmm_free_page_count() != virtual_before - 9u ||
        kheap_live_allocations() != 1u)
        scheduler_test_error = 25;
    if (!pmm_free_page(retained[8]) || start_process(&hello_test_image) ||
        pmm_free_pages() != 8u || vmm_free_page_count() != virtual_before - 9u ||
        kheap_live_allocations() != 1u)
        scheduler_test_error = 26;
    kfree(heap_pressure);
    if (kheap_live_allocations() != 0 || kheap_allocated_pages() != 0 ||
        pmm_free_pages() != 9u || !start_process(&hello_test_image) ||
        pmm_free_pages() != 0 || vmm_free_page_count() != virtual_before - 17u ||
        kheap_live_allocations() != 1u + FILE_STANDARD_COUNT)
        scheduler_test_error = 27;
    scheduler_test_stage = 3;
    for (;;) __asm__ volatile ("cli; hlt");
}

/* The bootstrap and these workers run with IF clear for deterministic batches.
   The reclamation context must run even when a worker exits with IF clear. */
static uint32_t lifecycle_stacks[SCHEDULER_MAX_THREADS];

static void lifecycle_worker(void)
{
    uint32_t local;
    uint32_t index = scheduler_test_counts[0]++;
    if (index >= SCHEDULER_MAX_THREADS) {
        scheduler_test_error = 50;
        return;
    }
    lifecycle_stacks[index] = (uint32_t)&local;
}

static bool stacks_reclaimed(uint32_t count, uint32_t physical, uint32_t virtual_pages)
{
    PagingMapping mapping;
    if (scheduler_test_counts[0] != count || pmm_free_pages() != physical ||
        vmm_free_page_count() != virtual_pages)
        return false;
    for (uint32_t i = 0; i < count; ++i) {
        if (!lifecycle_stacks[i] || paging_query(lifecycle_stacks[i], &mapping))
            return false;
    }
    return true;
}

static void lifecycle_final(void)
{
    uint32_t flags;
    __asm__ volatile ("pushfl; popl %0" : "=r" (flags));
    if (!(flags & 0x200u) || !scheduler_sleep(2))
        scheduler_test_error = 51;
    scheduler_test_stage = 6;
}

static void lifecycle_parent(void)
{
    if (!scheduler_create(lifecycle_final))
        scheduler_test_error = 52;
}

void scheduler_test_lifecycle(void)
{
    (void)irq_save();
    uint32_t physical = pmm_free_pages();
    uint32_t virtual_pages = vmm_free_page_count();

    if (scheduler_create(lifecycle_worker) ||
        !scheduler_start(lifecycle_worker, lifecycle_worker) || scheduler_create(0))
        scheduler_test_error = 53;
    scheduler_yield();
    if (!stacks_reclaimed(2, physical, virtual_pages))
        scheduler_test_error = 54;

    /* Each wave fills the worker table and returns every stack and slot. */
    for (uint32_t cycle = 0; cycle < 16 && !scheduler_test_error; ++cycle) {
        scheduler_test_counts[0] = 0;
        for (uint32_t i = 0; i < SCHEDULER_MAX_THREADS; ++i) {
            lifecycle_stacks[i] = 0;
            if (!scheduler_create(lifecycle_worker))
                scheduler_test_error = 55;
        }
        if (scheduler_create(lifecycle_worker) || scheduler_test_counts[0] != 0 ||
            pmm_free_pages() != physical - 4u * SCHEDULER_MAX_THREADS ||
            vmm_free_page_count() != virtual_pages - 4u * SCHEDULER_MAX_THREADS)
            scheduler_test_error = 56;
        scheduler_yield();
        if (!stacks_reclaimed(SCHEDULER_MAX_THREADS, physical, virtual_pages))
            scheduler_test_error = 57;
    }

    /* After bootstrap retirement, idle must reclaim the last worker with
       no runnable successor. */
    __asm__ volatile ("sti" : : : "memory");
    if (!scheduler_create(lifecycle_parent))
        scheduler_test_error = 58;
    scheduler_finish_bootstrap();
}

extern const uint8_t user_preempt_start[], user_preempt_end[];

static void user_test_kernel_worker(void)
{
    for (;;) {
        uint32_t directory;
        __asm__ volatile ("mov %%cr3, %0" : "=r" (directory) : : "memory");
        if (directory != paging_directory_physical)
            scheduler_test_error = 71;
        ++scheduler_test_counts[0];
    }
}

static void user_test_empty_worker(void) { }

void scheduler_test_user(void)
{
    uint32_t address = hello_test_image.text_address;
    const ProcessImage image = {
        .entry = address,
        .text_address = address,
        .text_bytes = user_preempt_start,
        .text_size = (uint32_t)user_preempt_end - (uint32_t)user_preempt_start
    };
    if (start_process(&image))
        scheduler_test_error = 72;
    __asm__ volatile ("sti" : : : "memory");
    if (!scheduler_start(user_test_kernel_worker, user_test_empty_worker))
        scheduler_test_error = 73;
    /* User EFLAGS.IF must be set independently of the creator's IF. */
    uint32_t flags = irq_save();
    if (!start_process(&image))
        scheduler_test_error = 74;
    irq_restore(flags);
    scheduler_test_stage = 8;
    for (;;) { }
}

extern const uint8_t user_bad_write_start[], user_bad_write_end[];
extern const uint8_t user_page_fault_start[], user_page_fault_end[];
extern const uint8_t user_instruction_fault_start[], user_instruction_fault_end[];
extern const uint8_t user_write_exit_start[], user_write_exit_end[];

static bool process_cleanup_done(uint32_t physical, uint32_t virtual_pages)
{
    uint32_t start = timer_ticks;
    while (pmm_free_pages() != physical || vmm_free_page_count() != virtual_pages ||
           kheap_live_allocations() != 0 || kheap_allocated_pages() != 0) {
        if ((uint32_t)(timer_ticks - start) >= 50u)
            return false;
        scheduler_yield();
    }
    return true;
}

void scheduler_test_syscalls(void)
{
    const uint8_t *starts[] = {user_bad_write_start, user_page_fault_start,
                               user_instruction_fault_start};
    const uint8_t *ends[] = {user_bad_write_end, user_page_fault_end,
                             user_instruction_fault_end};
    uint32_t physical = pmm_free_pages();
    uint32_t virtual_pages = vmm_free_page_count();
    ProcessImage write_exit = hello_test_image;
    write_exit.text_bytes = user_write_exit_start;
    write_exit.text_size = (uint32_t)user_write_exit_end - (uint32_t)user_write_exit_start;
    __asm__ volatile ("sti" : : : "memory");
    if (!scheduler_start(user_test_empty_worker, user_test_empty_worker) ||
        !process_cleanup_done(physical, virtual_pages))
        scheduler_test_error = 80;

    /* Publish two processes before either can run. Each owns its Process
       object and descriptors, and both must return to the empty baseline. */
    uint32_t flags = irq_save();
    if (!start_process(&write_exit) || !start_process(&write_exit) ||
        kheap_live_allocations() != 2u * (1u + FILE_STANDARD_COUNT))
        scheduler_test_error = 86;
    irq_restore(flags);
    if (!process_cleanup_done(physical, virtual_pages))
        scheduler_test_error = 87;

    /* Go past the slot count, so releasing pages alone cannot pass. */
    for (uint32_t i = 0; i <= SCHEDULER_MAX_THREADS && !scheduler_test_error; ++i) {
        if (!start_process(&write_exit) || !process_cleanup_done(physical, virtual_pages))
            scheduler_test_error = 81;
    }
    /* Leave room on VGA for the lifecycle messages and both fault reports. */
    clear_screen();
    for (uint32_t i = 0; i < 3 && !scheduler_test_error; ++i) {
        ProcessImage image = hello_test_image;
        image.text_bytes = starts[i];
        image.text_size = (uint32_t)ends[i] - (uint32_t)starts[i];
        if (!start_process(&image) || !process_cleanup_done(physical, virtual_pages))
            scheduler_test_error = 82 + i;
    }
    if (!start_process(&write_exit) || !process_cleanup_done(physical, virtual_pages))
        scheduler_test_error = 85;
    scheduler_test_stage = 9;
    for (;;) { }
}
