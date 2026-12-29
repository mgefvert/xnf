# Kernel threads and user contexts

XNF has a single-CPU scheduler. Normal boot starts the terminal input worker
and loads the `cmd.x` shell after initializing memory and I/O. The worker
sleeps on the keyboard wait queue when there are no keys to process. Test
builds retain the bootstrap idle loop so
host-selected allocator and scheduler fixtures can start from a clean state.
The scheduler provides preemption, timed sleep, event waits, and runtime worker
creation.

## Startup and lifetime

`scheduler_start(first, second)` in [kernel/include/scheduler.h](../kernel/include/scheduler.h) starts
with the calling bootstrap context and optionally a pair of workers. Normal
boot passes two null entries and launches the user process separately. The
call requires initialized VMM and normal single-CPU context. With two valid
entries it allocates both 16 KiB stacks before making the pair runnable and
rolls back a partial allocation. A mixed null and non-null pair or repeated
startup returns false. The call restores the original IF.

`scheduler_create(entry)` creates another runnable worker from normal context
after startup. There are eight worker slots, including the startup pair.
Bootstrap and idle have separate contexts. Creation allocates a zeroed 16 KiB
VMM stack and publishes the completed frame under a preemption guard. It returns
false for a null entry, inactive scheduler, full worker table, or stack allocation
failure. Kernel workers created by either API inherit the caller's IF. With
IRQs enabled, a worker can run before the creation call returns.

`start_process(image)` in [kernel/include/process.h](../kernel/include/process.h) takes a
kernel-resident image after scheduler startup. A typed `Process` object owns
the private address space and [descriptor table](IO.md#standard-descriptors).
Its single user thread holds one reference and owns a worker slot and 16 KiB
supervisor stack. Startup publishes the thread after setup and rolls back
partial initialization on failure. Processes begin in ring 3 with IF set and
IOPL zero. `start_process_from_path()` reads and validates an [XNF executable](FILEIO.md#xnf-executables)
before using the same scheduler path.

The bootstrap context retains its existing stack and can also sleep. Normal
boot calls `scheduler_finish_bootstrap()` after startup, permanently removing
that context from scheduling. It requires enabled IRQs and no preemption guard;
it does not return. The existing assembly halt is a fallback if `kernel_main`
ever returns. All ordinary contexts have equal priority. Kernel workers
use the bootstrap directory, and process contexts use their own directories
with shared supervisor mappings. A separate idle context uses a permanent
4 KiB stack inside the validated kernel extent.

Returning from a worker entry ends the thread. Return outside preemption guards
after releasing any resources owned by the entry. With IRQs masked, the exit path
marks the worker exited and requests a switch. The scheduler runs idle on its
permanent stack so it can release the worker's stack through VMM in normal
context. Only then does idle make the worker slot reusable and yield. If no
ordinary context is ready, idle continues halting between IRQs. Bootstrap
retirement leaves the original boot stack in the reserved kernel extent.
A process leaves through the exit syscall or a user fault. Idle switches to
the bootstrap CR3 before releasing the thread's Process reference. The
Object Manager destructor releases the descriptor table and address space.
Idle frees the thread's kernel stack and clears its slot. Joining, canceling
other threads, and kernel stack guard pages remain future work.

A foreground launch through `SYS_RUN` attaches a completion record on the
parent's supervisor stack before making the child runnable. The parent
checks completion and sleeps through the scheduler wait queue. Idle
publishes the child's status and wakes the parent after releasing the
child's resources and logging its exit. A child that finishes before the
parent starts waiting leaves a completed record for the parent to read.

The console prints `[process N] started` when setup succeeds and
`[process N] exited` after cleanup, including after a user fault. The number
is the scheduler slot and can be reused.

## Switching

The PIT interrupts approximately every 10 ms. Each IRQ chooses the next
ready ordinary context in round-robin order; `scheduler_yield()` uses a
ring-0 software interrupt to make the same selection explicitly. Before
startup both paths resume their original frame. The interrupt gates clear IF
during selection, and the timer acknowledges the PIC before switching stacks
and returning. If preemption is disabled, the interrupted thread continues and
the switch is deferred until the outermost guard is released. If that release
occurs with IF disabled, the next interrupt after IF is restored reconsiders it.

`scheduler_sleep(ticks)` sleeps the current thread for at least the requested
number of PIT ticks. It accepts `1..0x7fffffff` ticks in normal context with
IRQs enabled, scheduling active, and no preemption guard held; otherwise it
returns false without sleeping. It masks IRQs while recording the deadline
and switching, so a timer cannot be lost between the check and sleep. Wakeup
uses modular tick arithmetic and works across 32-bit wrap. Deadlines must be
within half the tick range; the comparison assumes a sleeper is examined
within half a counter cycle of its deadline.

The scheduler selects idle when no ordinary context is ready or when a worker
stack needs reclamation. Its `STI; HLT` loop wakes on an IRQ, and the scheduler
switches to a ready context when its deadline arrives.

The saved frame contains the segment selectors and PUSHAD registers followed
by EIP, CS, and EFLAGS. A ring-3 frame also carries the user ESP and SS.
With IF clear, scheduling updates CR3 and the TSS's ESP0 for the selected
process before assembly restores its frame. Shared supervisor mappings keep
the dispatcher and both kernel stacks reachable across the CR3 change.
The first kernel-worker frame enters an assembly trampoline. The first
process frame returns directly to the image entry and user stack with IRETD.
The stub establishes kernel selectors and clears DF before calling C, then
restores the interrupted segments, IF and DF. Floating-point, MMX and SIMD
state are outside the saved context and must be avoided by the current
workers and built-in user fixtures.

## Wait queues

Zero-initialize a `WaitQueue` and keep it at a stable address while producers
and consumers can access it. An ordinary thread calls
`wait_queue_wait(queue, condition, context)` with IRQs enabled, scheduling
active, and no preemption guard held. Invalid arguments or execution context
return false.

The condition runs with IRQs masked. It returns true when ready and can claim
the event before returning, for example by removing one byte from an input
buffer. Keep the callback short, leave IRQs masked, and avoid yielding or
blocking. If it returns false, the scheduler queues the current thread and
switches away with IRQs still masked.
After a wake, the thread rechecks the condition with IRQs masked. The call
returns true once the condition succeeds and restores the caller's IF.

Producers publish data before calling `wait_queue_wake_one(queue)`. A thread
producer masks IRQs across both operations. A maskable IRQ handler already
runs with IF clear. The wake operation unlinks the oldest waiter and makes
it runnable for the next scheduling decision. It preserves IF, allocates
nothing, and returns false for an empty queue. Readiness lives in the
producer's state, so an event published before a consumer waits is available
at its first check. Use one queue for consumers of the same readiness
condition and issue a wake for each newly available item when consumers may
be blocked.

## Preemption and shared services

`preempt_disable()` and `preempt_enable()` nest on this one CPU, preserving
the caller's IF. Short IRQ-masked sections protect the nesting counter; timer
IRQs still run while a guard is held if IF was enabled. The guard prevents
thread switches but does not exclude exceptions, IRQ handlers, or other CPUs.
Never sleep or yield while it is held. Unbalanced enable or nesting overflow is
fatal. This is not a spinlock, an SMP lock, or a general blocking primitive.

VMM, heap, console, and object-manager transactions use these guards internally.
They remain normal-context services; IRQ handlers must not allocate or use the
object manager. Console calls serialize whole operations, while fatal reports
never wait for an interrupted thread's console lock. The object manager drops
its guard before invoking a destructor. See [MEMORY.md](MEMORY.md),
[HEAP.md](HEAP.md), [IO.md](IO.md), and [OBJECTS.md](OBJECTS.md).
Caller-owned containers, object bodies, and multi-call transactions still need
explicit synchronization or exclusive ownership. SMP remains future work.

## Validation

`python tests/scheduler_qemu.py --build cmake-build-tests` runs independent
128/512 MiB guests. Cooperative workers repeatedly switch with IF disabled and
check register/flag and stack preservation. Separate CPU-bound workers never
yield; the host verifies that both keep progressing as timer ticks advance,
checks their separate stacks and control registers, and inspects QEMU logs for
faults and resets. Further guests exercise nested guards with continuing ticks,
concurrent allocator/object/console work, destructors that sleep, tick wrap,
all threads sleeping, idle, and wakeup. Lifecycle guests repeatedly fill and drain
the worker table, verify stack unmapping and restoration of physical and virtual
page counts, and check that idle reclaims the last worker after bootstrap
retirement. A memory-pressure guest verifies rollback and retry when the second
startup stack or a process supervisor stack fails to allocate, and checks
runtime creation under exhaustion.
Wait-queue guests cover events published before waiting, FIFO wakeup,
rechecking after a wake with no data, and IRQ0 pending during the condition
check. The IRQ producer verifies that the waiter was visible when it delivered
the event. The ring-3 fixture checks its stack, selectors and flags while it
runs. QEMU must show repeated timer IRQs from the user instruction range under
the private CR3, with kernel execution under the bootstrap CR3 between them.
Syscall fixtures check rejected ranges, recovery after two user faults, and
repeated process cleanup. The host compares the full PMM and VMM ownership
bitmaps before and after the run.
Expected test artifacts remain in the build directory.

`python tests/hello_qemu.py --build cmake-build-tests` checks the built-in
greeting in 128/512 MiB guests, including quiet idle while waiting and after
exit, timer progress, bootstrap retirement, type-ahead, and process page
reclamation.
