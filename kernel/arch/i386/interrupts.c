/*
 * Decode CPU exception frames and apply kernel or user fault policy.
 */

#include "interrupt_frame.h"
#include "conio.h"
#include "process.h"

/* The stubs insert vector/error words between registers and the CPU frame. */
typedef struct ExceptionFrame {
    SavedRegisters registers;
    uint32_t vector;
    uint32_t error_code;
    InterruptReturn resume;
} ExceptionFrame;

_Static_assert(__builtin_offsetof(ExceptionFrame, resume) == 56, "exception IRETD offset");

static const char *exception_name(uint32_t vector)
{
    static const char *const names[32] = {
        "Divide Error", "Debug", "Non-maskable Interrupt", "Breakpoint",
        "Overflow", "BOUND Range Exceeded", "Invalid Opcode",
        "Device Not Available", "Double Fault", "Coprocessor Segment Overrun",
        "Invalid TSS", "Segment Not Present", "Stack-Segment Fault",
        "General Protection Fault", "Page Fault", "Reserved",
        "x87 Floating-Point Exception", "Alignment Check", "Machine Check",
        "SIMD Floating-Point Exception", "Virtualization Exception",
        "Control Protection Exception", "Reserved", "Reserved", "Reserved",
        "Reserved", "Reserved", "Reserved", "Hypervisor Injection Exception",
        "VMM Communication Exception", "Security Exception", "Reserved"
    };

    return vector < 32 ? names[vector] : "Unknown Exception";
}

void exception_handler(const ExceptionFrame *frame)
{
    uint32_t fault_address = 0;
    /* NMI, double fault, and machine check describe system conditions even
       when the interrupted instruction happened to be in a user process. */
    bool user_fault = (frame->resume.cs & 3u) == 3u && frame->vector != 2u &&
                      frame->vector != 8u && frame->vector != 18u &&
                      process_current_address_space() != 0;

    /* Error-code meanings depend on the exception vector. Decode page-fault
       bits only for vector 14, never for an unrelated exception's error word. */
    if (frame->vector == 14) {
        /* Capture CR2 before console output could cause another page fault. */
        __asm__ volatile ("mov %%cr2, %0" : "=r" (fault_address) : : "memory");
    }

    kprintf("%s %d: %s\n", user_fault ? "User fault" : "Exception",
            frame->vector, exception_name(frame->vector));
    kprintf("Error code: %x\n", frame->error_code);
    kprintf("EIP: %x  CS: %x  EFLAGS: %x\n",
            frame->resume.eip, frame->resume.cs, frame->resume.eflags);

    if (frame->vector == 14) {
        kprintf("Faulting linear address (CR2): %x\n", fault_address);
        kprintf("Page fault: %s, %s, %s\n",
                (frame->error_code & (1u << 0)) ? "protection violation" : "non-present page",
                (frame->error_code & (1u << 1)) ? "write" : "read",
                (frame->error_code & (1u << 2)) ? "user" : "supervisor");
        kprintf("Reserved-bit violation: %s  Instruction fetch: %s\n",
                (frame->error_code & (1u << 3)) ? "yes" : "no",
                (frame->error_code & (1u << 4)) ? "yes" : "no");
    }

    if (user_fault)
        process_exit_current((uint8_t)(128u + frame->vector));

    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}
