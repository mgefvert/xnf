/*
 * Dispatch the ring-3 console-write and exit ABI through the saved frame.
 * Validate the complete user range before any byte can reach the console.
 */
#include "conio.h"
#include "interrupt_frame.h"
#include "process.h"

enum {
    SYS_CONSOLE_WRITE = 1,
    SYS_EXIT = 2,
    SYS_BAD_ADDRESS = -14,
    SYS_INVALID_ARGUMENT = -22,
    SYS_UNKNOWN_CALL = -38,
    CONSOLE_WRITE_MAX = 256
};

void syscall_handler(InterruptFrame *frame)
{
    SavedRegisters *registers = &frame->registers;
    const ProcessAddressSpace *space = process_current_address_space();
    if ((frame->resume.cs & 3u) != 3u || !space) {
        registers->eax = SYS_UNKNOWN_CALL;
        return;
    }

    switch (registers->eax) {
    case SYS_CONSOLE_WRITE: {
        uint32_t size = registers->ecx;
        if (size > CONSOLE_WRITE_MAX) {
            registers->eax = SYS_INVALID_ARGUMENT;
            return;
        }
        if (!address_space_user_readable(space, registers->ebx, size)) {
            registers->eax = SYS_BAD_ADDRESS;
            return;
        }
        /* The current CR3 remains installed and IF remains clear until
           return. User mappings are stable throughout the bounded copy. */
        const uint8_t *bytes = (const uint8_t *)registers->ebx;
        for (uint32_t i = 0; i < size; ++i)
            kputc(bytes[i]);
        registers->eax = size;
        return;
    }
    case SYS_EXIT:
        /* EBX holds the exit status. There is currently no waiting parent. */
        process_exit_current();
    default:
        registers->eax = SYS_UNKNOWN_CALL;
    }
}
