/*
 * Kernel initialization and launch of the boot-volume command shell.
 * Orders memory-manager handovers and keeps console work outside IRQ handlers.
 */

#include "types.h"
#include "conio.h"
#include "memory.h"
#include "paging.h"
#include "pmm.h"
#include "vmm.h"
#include "kheap.h"
#include "keyboard.h"
#include "object.h"
#include "panic.h"
#include "process.h"
#include "scheduler.h"
#include "terminal.h"
#ifdef XNF_BUILD_TESTS
#include "kernel_test.h"
#endif

/* IRQ0 changes this asynchronously. Volatile forces normal code to reload
   it; an aligned 32-bit read is atomic on the current single CPU. */
volatile uint32_t timer_ticks;

extern void interrupts_enable_and_halt(void);

void timer_handler(void)
{
    /* Do no printing or allocation here: the IRQ may interrupt those services
       while their normal-context state is only partly updated. */
    ++timer_ticks;
#ifdef XNF_BUILD_TESTS
    scheduler_test_wait_tick();
#endif
}

static void start_terminal(void)
{
    __asm__ volatile ("sti" : : : "memory");
    if (!scheduler_start(0, 0)) kernel_panic("Scheduler", "startup failed");
    if (!terminal_start()) kernel_panic("Terminal", "worker startup failed");
}

#ifdef XNF_BUILD_TESTS
/* Test guests may redirect here after initialization without changing their
   default allocator fixtures. */
void kernel_demo_start(void)
{
    start_terminal();
    if (!start_process(&builtin_hello_image)) kernel_panic("Process", "hello startup failed");
    scheduler_finish_bootstrap();
}
#endif

void kernel_main(void)
{
#ifdef XNF_BUILD_TESTS
    const uint32_t heartbeat_ticks = 100u; /* Approximately one second. */
    uint32_t last_displayed_ticks = 0;
#endif

    clear_screen();
    display_e820_map();
    memblock_init();
    memblock_dump();

    /* Build translations while direct physical access is still possible,
       activate them, then transfer physical ownership from memblock to PMM.
       VMM depends on both working translations and the retired bootstrap pool. */
    paging_prepare();
    paging_enable();
    pmm_init();
#ifdef XNF_BUILD_TESTS
    pmm_self_test();
#endif
    vmm_init();
    kheap_init();
    if (object_manager_init() != OBJECT_OK) kernel_panic("Object", "initialization failed");
    if (!keyboard_init()) kputs("PS/2 keyboard unavailable.\n");
#ifndef XNF_BUILD_TESTS
    if (!boot_volume_mount()) kernel_panic("Volume", "boot mount failed");
#endif

    kprintf("Kernel started.\n");

#ifdef XNF_BUILD_TESTS
    /* Leave the scheduler inactive for host-selected test entries and
       synthetic low-memory fixtures. */
    for (;;) {
        uint32_t ticks = timer_ticks;

        /* Unsigned subtraction handles a wrapping tick counter. The PIT's
           integer divisor makes the one-second interval approximate. */
        if ((uint32_t)(ticks - last_displayed_ticks) >= heartbeat_ticks) {
            last_displayed_ticks = ticks;
            kputc('.');
        }

        /* STI; HLT in assembly enables IRQ0 and sleeps until the next IRQ. */
        interrupts_enable_and_halt();
    }
#else
    start_terminal();
    if (!start_process_from_path(STRING_VIEW_LITERAL("boot:\\cmd.x")))
        kernel_panic("Process", "cmd.x startup failed");
    scheduler_finish_bootstrap();
#endif
}
