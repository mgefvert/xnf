# XNF interrupts and diagnostics

[kernel/arch/i386/interrupts.asm](../kernel/arch/i386/interrupts.asm) handles processor entry/exit, IDT/PIC/PIT
setup, timer and keyboard IRQs, and the yield and syscall gates. [kernel/arch/i386/interrupts.c](../kernel/arch/i386/interrupts.c)
interprets exception frames; [kernel/src/core/kernel.c](../kernel/src/core/kernel.c) owns timer bookkeeping and idle
policy. See [boot](BOOT.md) for the flat ring-0 segment assumptions.

## IDT and PIC

The IDT has 256 descriptors in reserved kernel `.bss`. Initialization clears
all descriptors, installs the 32 CPU exception gates, IRQ0, IRQ1, a ring-0 software
yield gate at `0x30`, and a ring-3-callable syscall gate at `0x80`, then loads
IDTR. All gates enter kernel code selector `0x08` and clear IF. Only the
syscall gate has DPL 3.

The legacy master/slave 8259 PICs initially occupy vector ranges that conflict
with CPU exceptions. Initialization remaps master IRQs to `0x20..0x27` and
slave IRQs to `0x28..0x2F`. It programs the IRQ2 cascade and 8086 mode, then
masks all lines except master IRQ0. The keyboard driver unmasks IRQ1 after
successful controller setup. IRQ2 remains masked, so slave IRQs cannot arrive
yet. Port `0x80` writes provide legacy delay between PIC commands.

| Ports | Device interface |
| --- | --- |
| `0x20`, `0x21` | Master PIC command/data |
| `0xA0`, `0xA1` | Slave PIC command/data |

## Uniform exception frames

Some CPU exceptions push an error code and others do not. The stubs push a
synthetic zero where needed, then push the vector number so C always sees
one layout. The common stub saves the general and data-segment registers,
installs kernel data selectors, and clears DF before calling C. Stack
alignment padding is below the saved frame. EBP holds the frame address.

The current `ExceptionFrame` matches these 32-bit words, beginning at the
lowest address handed to C:

| Byte offset | Field |
| --- | --- |
| 0, 4, 8, 12 | DS, ES, FS, GS |
| 16, 20, 24, 28 | EDI, ESI, EBP, PUSHAD's saved ESP |
| 32, 36, 40, 44 | EBX, EDX, ECX, EAX |
| 48, 52 | Vector, normalized error code |
| 56, 60, 64 | CPU-saved EIP, CS, EFLAGS |
| 68, 72 | CPU-saved user ESP and SS, present when entering from ring 3 |

PUSHAD's saved ESP records the kernel stack position at the register save.
The CPU appends the user ESP and SS after EFLAGS only on a privilege change.
The shared [frame definitions](../kernel/include/interrupt_frame.h) and the assembly
push order must change together.

The handler currently never returns. The common assembly epilogue nevertheless
restores segment and general registers, discards vector/error words, and uses
`IRETD` to restore the CPU frame if recovery is implemented later.

## Page faults and terminal errors

Vector 14 is a page fault. The C handler captures CR2 before console output
could cause another fault and overwrite the original faulting linear address.
It prints the vector, error code, instruction address, saved flags, and page
fault interpretation:

| Error bit | Meaning when set |
| --- | --- |
| 0 | Protection violation rather than a non-present mapping |
| 1 | Write rather than read access |
| 2 | User rather than supervisor access |
| 3 | Reserved paging bit violation |
| 4 | Instruction-fetch indication where the CPU/features provide it |

Faults raised by instructions in ring 3 report diagnostics and terminate
the process. Kernel faults, NMIs, double faults, and machine checks report
diagnostics and halt in `CLI; HLT`. Deliberate fault tests use disposable
guests and verify the address, error bits, and resulting execution state.

## System calls

The syscall stub saves the same register and CPU frames as IRQ0. The number
arrives in EAX, with arguments in EBX, ECX, and EDX. The dispatcher keeps IF clear
for its bounded console write and returns through IRETD with EAX replaced.
Call 1 is [descriptor write](IO.md#standard-descriptors). Call 2 terminates the
current process and never returns. EBX's low byte is the exit status.
A user fault reports 128 plus the exception vector. Call 3 reads from a descriptor. It enables IRQs
during the read and masks them again before copying bytes and returning.
The syscall frame stays on the blocked process's supervisor stack while a
terminal read waits. Calls 4 and 5 [open and close files](FILEIO.md#descriptor-abi).
Calls 6 and 7 open and enumerate directories. Open enables IRQs during lookup
after copying the validated path. Enumeration enables IRQs after validating
the output buffer and masks them again before copying the result.
Call 8 adjusts the [process heap break](MEMORY.md#private-user-address-spaces).
EBX holds the signed byte increment and EAX returns the old break or `-12`.
Calls 9 and 10 [query descriptor state and seek](FILEIO.md#descriptor-abi).
Call 11 runs a foreground executable. EBX and ECX pass an absolute path
as for `open`. EAX returns its exit status after cleanup or a negative
launch error. Call 12 takes a writable 8-byte buffer in EBX and writes
unsigned UTC seconds since 1970 from the maintained clock. An unavailable
wall clock returns `-5`. Call 13 [enumerates mounted volumes](FILEIO.md#descriptor-abi).
An unknown call returns `-38` in EAX.

## Timer and idle loop

The PIT generates the timer signal. During interrupt initialization, with CPU
interrupts disabled, XNF programs PIT channel 0 via command port `0x43` and
data port `0x40`. Command `0x34` selects a binary mode 2 rate generator with
low-byte-then-high-byte divisor writes. Divisor 11,932 rounds the approximately
1,193,182 Hz input to approximately 100 Hz. The PIC routes the pulses to IRQ0.

IRQ0 preserves the general and data-segment registers, establishes kernel
selectors, clears DF, aligns the C call sites, and
increments `timer_ticks`. It then asks the scheduler to select a saved frame;
when the experimental scheduler is inactive this is the interrupted frame.
When a normal-context preemption guard is held, IRQ0 still advances the tick
counter but resumes that same thread; scheduling is deferred until release.
It acknowledges the master PIC with end-of-interrupt command `0x20` before
restoring the selected frame and returning with `IRETD`. The software yield
gate uses the same frame without acknowledging the PIC. Console output and
allocation stay out of these handlers. See [threads](THREADS.md) for
the frame, startup, and execution restrictions.

An IRQ producer can publish readiness and call `wait_queue_wake_one()` with IF
clear. Waking only makes a thread runnable, so the handler can finish device
service and PIC acknowledgment before a scheduling decision switches stacks.
IRQ1 drains the keyboard controller before acknowledging the master PIC.
It wakes the terminal input worker for the next scheduling decision. The
worker wakes a stdin reader once a complete line is available.

Normal boot idles while the greeting process blocks for keyboard input and
again after it exits. Test builds retain a bootstrap loop that prints
occasional dots for independent fixtures.

`interrupts_enable_and_halt()` executes `STI; HLT`. STI delays recognition
through the following instruction, so a pending timer cannot arrive between
enabling IRQs and sleeping, leaving the kernel asleep until another IRQ.
The interrupt return restores the saved IF; this mechanism is distinct from
the short saved-EFLAGS guards used by [memory management](MEMORY.md).
