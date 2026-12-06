/*
 * Let QEMU queue a complete terminal line before launching the built-in reader.
 * The host releases the bootstrap thread only after observing the line.
 */
#include "panic.h"
#include "process.h"
#include "scheduler.h"
#include "terminal.h"

volatile uint32_t terminal_test_release;

void terminal_test_start(void)
{
    __asm__ volatile ("sti" : : : "memory");
    if (!scheduler_start(0, 0) || !terminal_start())
        kernel_panic("Terminal test", "startup failed");
    while (!terminal_test_release) {
        if (!scheduler_sleep(1))
            kernel_panic("Terminal test", "sleep failed");
    }
    if (!start_process(&builtin_hello_image))
        kernel_panic("Terminal test", "hello startup failed");
    scheduler_finish_bootstrap();
}
