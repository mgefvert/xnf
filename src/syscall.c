/*
 * Dispatch ring-3 console I/O and exit through the saved frame.
 * Validate the complete user range before transferring any bytes.
 */
#include "conio.h"
#include "interrupt_frame.h"
#include "keyboard.h"
#include "process.h"

enum {
    SYS_CONSOLE_WRITE = 1,
    SYS_EXIT = 2,
    SYS_CONSOLE_READ = 3,
    SYS_BAD_ADDRESS = -14,
    SYS_INVALID_ARGUMENT = -22,
    SYS_NO_DEVICE = -19,
    SYS_UNKNOWN_CALL = -38,
    CONSOLE_IO_MAX = 256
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
        if (size > CONSOLE_IO_MAX) {
            registers->eax = SYS_INVALID_ARGUMENT;
            return;
        }
        if (!address_space_user_access(space, registers->ebx, size, false)) {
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
    case SYS_CONSOLE_READ: {
        uint32_t size = registers->ecx;
        if (size > CONSOLE_IO_MAX) {
            registers->eax = SYS_INVALID_ARGUMENT;
            return;
        }
        if (!size) {
            registers->eax = 0;
            return;
        }
        if (!address_space_user_access(space, registers->ebx, size, true)) {
            registers->eax = SYS_BAD_ADDRESS;
            return;
        }

        /* Both the saved syscall frame and the temporary buffer stay on
           this process's supervisor stack while the scheduler runs others. */
        uint8_t buffer[CONSOLE_IO_MAX];
        __asm__ volatile ("sti" : : : "memory");
        uint32_t count = keyboard_read(buffer, size);
        __asm__ volatile ("cli" : : : "memory");
        if (!count) {
            registers->eax = SYS_NO_DEVICE;
            return;
        }
        uint8_t *bytes = (uint8_t *)registers->ebx;
        for (uint32_t i = 0; i < count; ++i)
            bytes[i] = buffer[i];
        registers->eax = count;
        return;
    }
    case SYS_EXIT:
        /* EBX holds the exit status. There is currently no waiting parent. */
        process_exit_current();
    default:
        registers->eax = SYS_UNKNOWN_CALL;
    }
}
