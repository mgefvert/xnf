/*
 * Single-CPU scheduler with kernel stacks for threads and user processes.
 * Shared kernel services use single-CPU preemption exclusion in normal context.
 */
#ifndef XNF_SCHEDULER_H
#define XNF_SCHEDULER_H

#include <stdbool.h>
#include "types.h"

typedef void (*KernelThreadEntry)(void);

/* Slots shared by kernel workers and user processes. Bootstrap and idle have
   separate contexts. */
#define SCHEDULER_MAX_THREADS 8u

/* Start once in normal context after VMM initialization. Pass two null entries
   for no initial workers, or two valid entries to start a pair. Both stacks
   are ready before scheduling begins. Failure leaves scheduling inactive.
   Workers inherit the caller's IF. The bootstrap caller remains runnable. */
bool scheduler_start(KernelThreadEntry first, KernelThreadEntry second);

/* Create a runnable thread after startup from normal context. The new thread
   inherits the caller's IF and may run before this call returns. On entry
   return outside preemption guards, the scheduler reclaims its stack and slot.
   Return false for a null entry, an inactive scheduler, or lack of a slot or
   stack memory. */
bool scheduler_create(KernelThreadEntry entry);

/* Switch to the next runnable context. Never yield within a critical section. */
void scheduler_yield(void);

/* Sleep for 1..0x7fffffff ticks. Requires active scheduling, enabled IRQs,
   and normal context outside preemption guards. Returns false on invalid use. */
bool scheduler_sleep(uint32_t ticks);

struct Thread;
typedef struct WaitQueue {
    struct Thread *head;
    struct Thread *tail;
} WaitQueue;

/* Zero-initialize before use and keep the queue alive while in use. The
   condition runs with IRQs masked and may claim ready data before returning
   true. It must be short and must never yield, block, or enable IRQs. A false
   result queues the caller and switches away atomically; waking rechecks the
   condition. Requires active scheduling and normal context with IRQs enabled
   outside preemption guards. Returns false on invalid use. */
bool wait_queue_wait(WaitQueue *queue, bool (*condition)(void *), void *context);

/* Make the oldest waiter runnable. Safe in normal context or a maskable IRQ
   handler. Preserves IF and returns true if a waiter was made runnable.
   Publish readiness before waking under the same IRQ exclusion. */
bool wait_queue_wake_one(WaitQueue *queue);

/* Permanently remove the bootstrap context from scheduling and run the other
   threads. Requires active scheduling, enabled IRQs, and no preemption guard. */
void scheduler_finish_bootstrap(void) __attribute__((noreturn));

#endif
