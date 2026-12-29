/*
 * Launch the hello fixture before input arrives or after QEMU queues a line.
 */
#include "kernel_test.h"
#include "panic.h"
#include "process.h"
#include "scheduler.h"
#include "terminal.h"

volatile uint32_t terminal_test_release;

static void start_hello(bool wait_for_input)
{
    __asm__ volatile ("sti" : : : "memory");
    if (!scheduler_start(0, 0) || !terminal_start())
        kernel_panic("Terminal test", "startup failed");
    while (wait_for_input && !terminal_test_release) {
        if (!scheduler_sleep(1))
            kernel_panic("Terminal test", "sleep failed");
    }
    if (!start_process(&hello_test_image))
        kernel_panic("Terminal test", "hello startup failed");
    scheduler_finish_bootstrap();
}

void hello_test_start(void)
{
    start_hello(false);
}

void terminal_test_start(void)
{
    start_hello(true);
}
