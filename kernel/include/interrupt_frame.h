/*
 * Register prefix and hardware return frame shared by the x86 entry stubs.
 * A privilege transition appends the interrupted ESP and SS after EFLAGS.
 */
#ifndef XNF_INTERRUPT_FRAME_H
#define XNF_INTERRUPT_FRAME_H

#include "types.h"

/* Matches SAVE_CONTEXT in kernel/arch/i386/interrupts.asm. */
typedef struct SavedRegisters {
    uint32_t ds, es, fs, gs;
    uint32_t edi, esi, ebp, saved_esp, ebx, edx, ecx, eax;
} SavedRegisters;

typedef struct InterruptReturn {
    uint32_t eip, cs, eflags;
} InterruptReturn;

typedef struct InterruptFrame {
    SavedRegisters registers;
    InterruptReturn resume;
} InterruptFrame;

_Static_assert(sizeof(SavedRegisters) == 48, "saved register frame size");
_Static_assert(sizeof(InterruptReturn) == 12, "IRETD frame size");
_Static_assert(sizeof(InterruptFrame) == 60, "interrupt and syscall frame size");

#endif
