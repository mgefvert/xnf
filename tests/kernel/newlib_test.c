/* Start the optional Newlib PE32 probe through the normal file loader. */
#ifdef XNF_NEWLIB_PROBE
#include "boot_info.h"
#include "kheap.h"
#include "panic.h"
#include "pmm.h"
#include "process.h"
#include "scheduler.h"
#include "vmm.h"

extern volatile uint32_t timer_ticks;
volatile uint32_t newlib_test_done;

void newlib_test_start(void)
{
    uint32_t physical = pmm_free_pages();
    uint32_t module_pages = (boot_module_size + PAGE_SIZE - 1u) / PAGE_SIZE;
    uint32_t virtual_pages = vmm_free_page_count();
    uint32_t objects = kheap_live_allocations();
    __asm__ volatile ("sti" : : : "memory");
    if (!scheduler_start(0, 0) || !boot_volume_mount())
        kernel_panic("Newlib test", "startup failed");

    uint32_t mounted = kheap_live_allocations();
    if (!start_process_from_path(STRING_VIEW_LITERAL("boot:\\newlib.x")))
        kernel_panic("Newlib test", "newlib.x failed to load");
    uint32_t start = timer_ticks;
    do {
        if (timer_ticks - start >= 100 || !scheduler_sleep(1))
            kernel_panic("Newlib test", "process cleanup timed out");
    } while (kheap_live_allocations() != mounted);

    if (volume_unmount(STRING_VIEW_LITERAL("boot")) ||
        kheap_live_allocations() != objects || pmm_free_pages() != physical + module_pages ||
        vmm_free_page_count() != virtual_pages)
        kernel_panic("Newlib test", "resources leaked");
    newlib_test_done = 1;
    scheduler_finish_bootstrap();
}
#endif
