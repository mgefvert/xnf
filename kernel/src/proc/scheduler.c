/*
 * Round-robin scheduler for kernel threads and single-threaded user processes.
 * Interrupt assembly restores frames and installs the selected CPU context.
 */
#include <stddef.h>
#include "conio.h"
#include "interrupt_frame.h"
#include "process_internal.h"
#include "scheduler.h"
#include "irq.h"
#include "vmm.h"
#include "panic.h"
#include "preempt.h"

#define THREAD_COUNT (1u + SCHEDULER_MAX_THREADS)
#define STACK_PAGES 4u
#define STACK_BYTES (STACK_PAGES * PAGE_SIZE)
#define INTERRUPT_FLAG 0x200u
#define INITIAL_EFLAGS 0x2u
/* GDT selectors from kernel/boot/kernel.asm, with RPL 3 for the user pair. */
#define KERNEL_CODE 0x08u
#define KERNEL_DATA 0x10u
#define USER_CODE 0x1Bu
#define USER_DATA 0x23u

typedef InterruptFrame ThreadFrame;

typedef struct UserThreadFrame {
    ThreadFrame frame;
    uint32_t esp, ss;
} UserThreadFrame;

_Static_assert(__builtin_offsetof(UserThreadFrame, esp) == 60, "user ESP offset");
_Static_assert(sizeof(UserThreadFrame) == 68, "user frame size");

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
    Process *process;
    ProcessCompletion *completion;
    uint8_t exit_status;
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
extern void scheduler_switch_context(uint32_t directory_physical, uint32_t kernel_stack_top);
extern void interrupts_enable_and_halt(void);
extern volatile uint32_t timer_ticks;

/* Called before a new process can run, or while the idle reaper is pinned. */
static void log_process_event(const Thread *thread, const char *event)
{
    unsigned int column, row;
    kgetcursor(&column, &row);
    if (column != 0)
        kputc('\n');
    kprintf("[process %d] %s\n", (int)(thread - threads), event);
}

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
        bool user_thread = exited->process != NULL;
        process_release(exited->process);
        exited->process = NULL;
        if (!vmm_free_pages(exited->stack)) kernel_panic("Scheduler", "stack reclamation failed");
        if (user_thread)
            log_process_event(exited, "exited");
        flags = irq_save();
        /* Publish only after logging and reclaiming the child. The waiting
           parent's kernel stack remains live until this pointer is detached. */
        ProcessCompletion *completion = exited->completion;
        uint8_t status = exited->exit_status;
        *exited = (Thread){0};
        exited = NULL;
        if (completion) {
            completion->status = status;
            completion->done = true;
            wait_queue_wake_one(&completion->waiters);
        }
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
    frame->registers.ds = frame->registers.es = frame->registers.fs = frame->registers.gs = KERNEL_DATA;
    frame->resume.eip = (uint32_t)scheduler_thread_entry;
    frame->resume.cs = KERNEL_CODE;
    /* EFLAGS bit 1 is reserved and always set. New threads inherit only IF;
       in particular they begin with DF clear and do not inherit debug flags. */
    frame->resume.eflags = INITIAL_EFLAGS | (flags & INTERRUPT_FLAG);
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
    if (active || !vmm_is_initialized() || ((first == NULL) != (second == NULL)) ||
        (first && !create_thread(&threads[1], first, flags))) {
        irq_restore(flags);
        return false;
    }
    /* Publish the startup pair together so either both run or neither runs. */
    if (second && !create_thread(&threads[2], second, flags)) {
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

/* The caller holds a preemption guard until publication or rollback. */
static Thread *find_free_thread(void)
{
    if (active) {
        for (uint32_t slot = 1; slot < THREAD_COUNT; ++slot) {
            if (threads[slot].state == THREAD_FREE)
                return &threads[slot];
        }
    }
    return NULL;
}

bool scheduler_create(KernelThreadEntry entry)
{
    uint32_t flags;
    if (!entry) return false;
    __asm__ volatile ("pushfl; popl %0" : "=r" (flags));
    /* Keep the slot search, stack allocation and frame publication together.
       IRQ0 can still deliver ticks when the caller has interrupts enabled. */
    preempt_disable();
    Thread *thread = find_free_thread();
    bool created = thread && create_thread(thread, entry, flags);
    preempt_enable();
    return created;
}

static bool create_user_thread(Thread *thread, const ProcessLoadImage *image)
{
    void *stack = vmm_alloc_pages(STACK_PAGES);
    if (!stack)
        return false;
    Process *process = process_create(image);
    if (!process) {
        if (!vmm_free_pages(stack))
            kernel_panic("Scheduler", "process stack rollback failed");
        return false;
    }

    /* IRETD consumes the privilege tail and starts on the user stack. IF is
       set even for an IRQ-masked creator. IOPL and all other flags stay zero. */
    UserThreadFrame *frame = (UserThreadFrame *)((uint8_t *)stack + STACK_BYTES) - 1;
    SavedRegisters *registers = &frame->frame.registers;
    registers->ds = registers->es = registers->fs = registers->gs = USER_DATA;
    frame->frame.resume = (InterruptReturn){process->space.entry, USER_CODE,
                                             INITIAL_EFLAGS | INTERRUPT_FLAG};
    frame->esp = process->space.stack_top;
    frame->ss = USER_DATA;
    thread->frame = &frame->frame;
    thread->stack = stack;
    thread->process = process;
    thread->state = THREAD_READY;
    return true;
}

bool start_process(const ProcessImage *image)
{
    if (!image)
        return false;
    ProcessSegment segment = process_text_segment(image);
    ProcessLoadImage load = {image->entry, &segment, 1};
    return process_start_image(&load, NULL);
}

bool process_start_image(const ProcessLoadImage *image, ProcessCompletion *completion)
{
    preempt_disable();
    Thread *thread = find_free_thread();
    bool created = image && thread && create_user_thread(thread, image);
    if (created) {
        thread->completion = completion;
        log_process_event(thread, "started");
    }
    preempt_enable();
    return created;
}

static bool child_finished(void *context)
{
    const ProcessCompletion *completion = context;
    return completion->done;
}

int process_wait_completion(ProcessCompletion *completion)
{
    if (!wait_queue_wait(&completion->waiters, child_finished, completion))
        kernel_panic("Scheduler", "invalid foreground wait");
    return completion->status;
}

ProcessAddressSpace *process_current_address_space(void)
{
    return active && current->process ? &current->process->space : NULL;
}

FileTable *process_current_files(void)
{
    return active && current->process ? &current->process->files : NULL;
}

static ThreadFrame *select_thread(Thread *thread)
{
    if (thread != current) {
        current = thread;
        if (thread->process)
            scheduler_switch_context(thread->process->space.directory_physical,
                                     (uint32_t)thread->stack + STACK_BYTES);
        else
            scheduler_switch_context(paging_directory_physical, 0);
    }
    return thread->frame;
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
    if (exited)
        return select_thread(&idle);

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
            (candidate != &threads[0] || !bootstrap_finished))
            return select_thread(candidate);
    }
    return select_thread(&idle);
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
static void __attribute__((noreturn)) exit_current(void)
{
    (void)irq_save();
    if (!active || current == &threads[0] || current == &idle || preempt_disabled())
        kernel_panic("Scheduler", "invalid thread exit");
    current->state = THREAD_EXITED;
    exited = current;
    scheduler_yield();
    kernel_panic("Scheduler", "exited thread resumed");
}

void process_exit_current(uint8_t status)
{
    if (!process_current_address_space())
        kernel_panic("Scheduler", "process exit without a user context");
    current->exit_status = status;
    exit_current();
}

void __attribute__((noreturn)) scheduler_run_current(void)
{
    current->entry();
    exit_current();
}
