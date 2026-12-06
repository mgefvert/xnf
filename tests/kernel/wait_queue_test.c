/*
 * Wait-queue regression fixture for ready data, pending IRQ0, and FIFO wakes.
 * IRQ0 publishes an event while the IRQ test consumer is parked.
 */
#include "kernel_test.h"
#include "irq.h"
#include "scheduler.h"

extern volatile uint32_t scheduler_test_stage, scheduler_test_error;

static WaitQueue irq_queue, fifo_queue;
static volatile bool irq_armed;
static volatile uint32_t irq_events, irq_wakes;
static uint32_t fifo_tokens;
static volatile uint32_t fifo_checks[2], fifo_first, fifo_finished, fifo_order[2];

void scheduler_test_wait_tick(void)
{
    if (!irq_armed)
        return;
    irq_armed = false;
    ++irq_events;
    if (wait_queue_wake_one(&irq_queue))
        ++irq_wakes;
    else
        scheduler_test_error = 60;
}

static bool irq_ready(void *trigger)
{
    if (irq_events) {
        --irq_events;
        return true;
    }
    if (trigger && !irq_armed) {
        uint32_t flags;
        uint8_t pending;
        __asm__ volatile ("pushfl; popl %0" : "=r" (flags));
        if (flags & 0x200u) {
            scheduler_test_error = 61;
            return true;
        }
        irq_armed = true;
        /* OCW3 0x0A selects the master PIC's request register. Wait for
           IRQ0's pending bit while IF is clear, then report no ready data.
           If the wait unmasks before publishing the waiter, IRQ0 can miss it. */
        __asm__ volatile ("outb %0, $0x20" : : "a" ((uint8_t)0x0A) : "memory");
        do {
            __asm__ volatile ("inb $0x20, %0" : "=a" (pending));
        } while (!(pending & 1u));
    }
    return false;
}

static bool fifo_ready(void *context)
{
    uint32_t id = *(uint32_t *)context;
    if (!fifo_checks[0] && !fifo_checks[1])
        fifo_first = id;
    ++fifo_checks[id];
    if (!fifo_tokens)
        return false;
    --fifo_tokens;
    return true;
}

static void fifo_worker(uint32_t id)
{
    if (!wait_queue_wait(&fifo_queue, fifo_ready, &id)) {
        scheduler_test_error = 62;
        return;
    }
    uint32_t flags = irq_save();
    fifo_order[fifo_finished] = id;
    ++fifo_finished;
    irq_restore(flags);
}

static void fifo_worker_zero(void) { fifo_worker(0); }
static void fifo_worker_one(void) { fifo_worker(1); }

static void publish_token(void)
{
    uint32_t flags = irq_save();
    ++fifo_tokens;
    if (!wait_queue_wake_one(&fifo_queue))
        scheduler_test_error = 63;
    irq_restore(flags);
}

void scheduler_test_wait(void)
{
    __asm__ volatile ("sti" : : : "memory");
    if (!scheduler_start(fifo_worker_zero, fifo_worker_one) ||
        wait_queue_wake_one(&irq_queue)) {
        scheduler_test_error = 64;
        for (;;) { }
    }
    /* A producer may publish before any waiter exists. The durable event,
       rather than the empty wake call, makes the first wait return. */
    irq_events = 1;
    if (!wait_queue_wait(&irq_queue, irq_ready, 0) || irq_events || irq_wakes)
        scheduler_test_error = 65;

    while (!scheduler_test_error && (!fifo_checks[0] || !fifo_checks[1]))
        scheduler_yield();
    uint32_t first = fifo_first;
    /* A wake with no token should requeue the oldest worker behind its peer. */
    if (!wait_queue_wake_one(&fifo_queue))
        scheduler_test_error = 66;
    while (!scheduler_test_error && fifo_checks[first] < 2)
        scheduler_yield();
    if (fifo_checks[first ^ 1u] != 1 || fifo_finished)
        scheduler_test_error = 67;
    for (uint32_t i = 0; i < 2 && !scheduler_test_error; ++i) {
        publish_token();
        while (!scheduler_test_error && fifo_finished <= i)
            scheduler_yield();
    }
    if (fifo_finished != 2 || fifo_order[0] != (first ^ 1u) ||
        fifo_order[1] != first || wait_queue_wake_one(&fifo_queue))
        scheduler_test_error = 68;

    /* Repeat with the real hardware IRQ arriving inside the false check. */
    for (uint32_t i = 0; i < 8 && !scheduler_test_error; ++i) {
        uint32_t flags;
        if (!wait_queue_wait(&irq_queue, irq_ready, &irq_queue) ||
            irq_events || irq_armed || irq_wakes != i + 1u)
            scheduler_test_error = 69;
        __asm__ volatile ("pushfl; popl %0" : "=r" (flags));
        if (!(flags & 0x200u))
            scheduler_test_error = 70;
    }
    scheduler_test_stage = 7;
    for (;;) { }
}
