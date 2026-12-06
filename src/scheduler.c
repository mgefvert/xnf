/*
 * Round-robin scheduler for bootstrap and kernel threads with owned stacks.
 * Interrupt assembly owns frame entry/exit; all contexts share one address space.
 */
#include <stddef.h>
#include "scheduler.h"
#include "irq.h"
#include "vmm.h"
#include "panic.h"
#include "preempt.h"

#define THREAD_COUNT (1u + SCHEDULER_MAX_THREADS)
#define STACK_PAGES 4u
#define STACK_BYTES (STACK_PAGES * 4096u)
#define INTERRUPT_FLAG 0x200u

/* Must match PUSHAD followed by the same-privilege CPU IRETD frame. POPAD
   ignores saved_esp; IRETD leaves ESP immediately above this structure. */
typedef struct ThreadFrame {
    uint32_t edi, esi, ebp, saved_esp, ebx, edx, ecx, eax;
    uint32_t eip, cs, eflags;
} ThreadFrame;
typedef char frame_size_check[sizeof(ThreadFrame) == 44 ? 1 : -1];
typedef char frame_eip_check[__builtin_offsetof(ThreadFrame, eip) == 32 ? 1 : -1];

typedef enum ThreadState {
    THREAD_FREE,
    THREAD_READY,
    THREAD_SLEEPING,
    THREAD_WAITING,
    THREAD_EXITED
} ThreadState;

typedef struct Thread {
    ThreadFrame *frame;
    KernelThreadEntry entry;
    void *stack;
    uint32_t wake_tick;
    struct Thread *wait_next;
    ThreadState state;
} Thread;

static Thread threads[THREAD_COUNT];
static Thread idle;
/* Idle also reclaims exited workers from this permanent stack. */
static uint32_t idle_stack[1024] __attribute__((aligned(16)));
static Thread *current;
static Thread *exited;
static uint32_t next_candidate;
static bool active;
static bool reschedule_pending;
static bool bootstrap_finished;

extern void scheduler_thread_entry(void);
extern void interrupts_enable_and_halt(void);
extern volatile uint32_t timer_ticks;

static void idle_thread(void)
{
    for (;;) {
        uint32_t flags = irq_save();
        if (!exited) {
            /* Keep IRQs masked through the pending-work check and into STI; HLT. */
            interrupts_enable_and_halt();
            continue;
        }

        /* The selector keeps this context running until the pending exit is
           cleared. VMM runs here in thread context on the permanent stack. */
        irq_restore(flags);
        if (!vmm_free_pages(exited->stack)) kernel_panic("Scheduler", "stack reclamation failed");
        flags = irq_save();
        *exited = (Thread){0};
        exited = NULL;
        scheduler_yield();
        irq_restore(flags);
    }
}

static void prepare_thread(Thread *thread, void *stack, KernelThreadEntry entry,
                           uint32_t flags, uint32_t stack_bytes)
{
    /* VMM and .bss supply zeroed stacks. Place the artificial frame at the
       high end so the first IRETD exposes an aligned, empty downward stack. */
    ThreadFrame *frame = (ThreadFrame *)((uint8_t *)stack + stack_bytes - sizeof(ThreadFrame));
    frame->eip = (uint32_t)scheduler_thread_entry;
    frame->cs = 0x08u;
    /* EFLAGS bit 1 is reserved and always set. New threads inherit only IF;
       in particular they begin with DF clear and do not inherit debug flags. */
    frame->eflags = 0x2u | (flags & INTERRUPT_FLAG);
    thread->frame = frame;
    thread->entry = entry;
    thread->stack = stack;
    thread->state = THREAD_READY;
}

static bool create_thread(Thread *thread, KernelThreadEntry entry, uint32_t flags)
{
    void *stack = vmm_alloc_pages(STACK_PAGES);
    if (!stack)
        return false;
    prepare_thread(thread, stack, entry, flags, STACK_BYTES);
    return true;
}

bool scheduler_start(KernelThreadEntry first, KernelThreadEntry second)
{
    uint32_t flags = irq_save();
    if (active || !first || !second || !vmm_is_initialized() ||
        !create_thread(&threads[1], first, flags)) {
        irq_restore(flags);
        return false;
    }
    /* Publish the startup pair together so either both run or neither runs. */
    if (!create_thread(&threads[2], second, flags)) {
        if (!vmm_free_pages(threads[1].stack)) kernel_panic("Scheduler", "stack rollback failed");
        threads[1] = (Thread){0};
        irq_restore(flags);
        return false;
    }
    prepare_thread(&idle, idle_stack, idle_thread, INTERRUPT_FLAG, sizeof(idle_stack));
    threads[0].state = THREAD_READY;
    current = &threads[0];
    next_candidate = 1;
    active = true;
    irq_restore(flags);
    return true;
}

bool scheduler_create(KernelThreadEntry entry)
{
    uint32_t flags, slot;
    bool created = false;
    if (!entry) return false;

    /* Keep the slot search, stack allocation and frame publication together.
       IRQ0 can still deliver ticks when the caller has interrupts enabled. */
    preempt_disable();
    if (active) {
        __asm__ volatile ("pushfl; popl %0" : "=r" (flags));
        for (slot = 1; slot < THREAD_COUNT; ++slot) {
            if (threads[slot].state == THREAD_FREE) {
                created = create_thread(&threads[slot], entry, flags);
                break;
            }
        }
    }
    preempt_enable();
    return created;
}

/* Called only from interrupt gates with IF clear. Before startup, return the
   same frame so ordinary boot and its disposable tests retain their behavior. */
ThreadFrame *scheduler_select(ThreadFrame *frame)
{
    uint32_t i, now;
    if (!active) return frame;
    if (preempt_disabled()) {
        reschedule_pending = true;
        return frame;
    }
    reschedule_pending = false;
    current->frame = frame;
    if (exited) {
        current = &idle;
        return current->frame;
    }

    now = timer_ticks;
    for (i = 0; i < THREAD_COUNT; ++i) {
        /* Deadlines at most half the counter range away make signed modular
           subtraction unambiguous even when the 32-bit tick counter wraps. */
        if (threads[i].state == THREAD_SLEEPING && (int)(now - threads[i].wake_tick) >= 0)
            threads[i].state = THREAD_READY;
    }
    for (i = 0; i < THREAD_COUNT; ++i) {
        Thread *candidate = &threads[next_candidate];
        next_candidate = (next_candidate + 1u) % THREAD_COUNT;
        if (candidate->state == THREAD_READY &&
            (candidate != &threads[0] || !bootstrap_finished)) {
            current = candidate;
            return current->frame;
        }
    }
    current = &idle;
    return current->frame;
}

/* Called by the outermost preemption-enable with IRQs masked. */
bool scheduler_take_pending(void)
{
    bool pending = active && reschedule_pending;
    reschedule_pending = false;
    return pending;
}

bool scheduler_sleep(uint32_t ticks)
{
    uint32_t flags = irq_save();
    if (!active || current == &idle || !ticks || ticks > 0x7FFFFFFFu ||
        !(flags & INTERRUPT_FLAG) || preempt_disabled()) {
        irq_restore(flags);
        return false;
    }
    /* Mark sleep and switch with IRQs masked so a tick cannot be lost between
       checking time and parking. IRETD resumes here with IF still clear. */
    current->wake_tick = timer_ticks + ticks;
    current->state = THREAD_SLEEPING;
    scheduler_yield();
    irq_restore(flags);
    return true;
}

bool wait_queue_wait(WaitQueue *queue, bool (*condition)(void *), void *context)
{
    uint32_t flags = irq_save();
    if (!queue || !condition || !active || current == &idle ||
        !(flags & INTERRUPT_FLAG) || preempt_disabled()) {
        irq_restore(flags);
        return false;
    }

    while (!condition(context)) {
        /* Keep IRQs masked from the failed check through the switch. A
           producer can only run after this thread is visible on the queue. */
        current->state = THREAD_WAITING;
        if (queue->tail)
            queue->tail->wait_next = current;
        else
            queue->head = current;
        queue->tail = current;
        /* Wakeup unlinks the thread. IRETD resumes with IF still clear so
           the next check can claim the event or enqueue again atomically. */
        scheduler_yield();
    }
    irq_restore(flags);
    return true;
}

bool wait_queue_wake_one(WaitQueue *queue)
{
    uint32_t flags = irq_save();
    Thread *thread = queue ? queue->head : NULL;
    if (thread) {
        queue->head = thread->wait_next;
        if (!queue->head)
            queue->tail = NULL;
        thread->wait_next = NULL;
        thread->state = THREAD_READY;
    }
    irq_restore(flags);
    return thread != NULL;
}

void scheduler_finish_bootstrap(void)
{
    uint32_t flags = irq_save();
    if (!active || current != &threads[0] || !(flags & INTERRUPT_FLAG) || preempt_disabled())
        kernel_panic("Scheduler", "invalid bootstrap finish");
    /* Once marked, the bootstrap frame must never be selected again. Keeping
       IRQs masked through the switch makes this transition indivisible. */
    bootstrap_finished = true;
    scheduler_yield();
    kernel_panic("Scheduler", "finished bootstrap resumed");
}

/* The software interrupt leaves this stack live until it restores idle's
   frame. Only idle may release the stack once it has taken over. */
void __attribute__((noreturn)) scheduler_run_current(void)
{
    current->entry();
    (void)irq_save();
    if (current == &idle || preempt_disabled())
        kernel_panic("Scheduler", "invalid thread exit");
    current->state = THREAD_EXITED;
    exited = current;
    scheduler_yield();
    kernel_panic("Scheduler", "exited thread resumed");
}
