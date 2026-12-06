/*
 * Dispatch ring-3 descriptor I/O and exit through the saved frame.
 * Validate the complete user range before transferring any bytes.
 */
#include "interrupt_frame.h"
#include "process.h"

enum {
    SYS_WRITE = 1,
    SYS_EXIT = 2,
    SYS_READ = 3,
    SYS_BAD_DESCRIPTOR = -9,
    SYS_BAD_ADDRESS = -14,
    SYS_INVALID_ARGUMENT = -22,
    SYS_NO_DEVICE = -19,
    SYS_UNKNOWN_CALL = -38,
    IO_MAX = 256
};

static uint32_t transfer(const ProcessAddressSpace *space, const SavedRegisters *registers,
                         const FileOperations *operations, bool read)
{
    uint32_t address = registers->ecx;
    uint32_t size = registers->edx;
    if (size > IO_MAX)
        return SYS_INVALID_ARGUMENT;
    if (!size)
        return 0;
    if (!address_space_user_access(space, address, size, read))
        return SYS_BAD_ADDRESS;
    if (!read)
        return operations->write((const uint8_t *)address, size);

    /* The syscall frame, temporary buffer, and owned file reference stay
       live on this process's supervisor stack while it waits for input. */
    uint8_t buffer[IO_MAX];
    __asm__ volatile ("sti" : : : "memory");
    uint32_t count = operations->read(buffer, size);
    __asm__ volatile ("cli" : : : "memory");
    if (!count)
        return SYS_NO_DEVICE;
    uint8_t *bytes = (uint8_t *)address;
    for (uint32_t i = 0; i < count; ++i)
        bytes[i] = buffer[i];
    return count;
}

static uint32_t descriptor_io(const ProcessAddressSpace *space, const SavedRegisters *registers,
                              bool read)
{
    Object *file = process_acquire_file(registers->ebx);
    if (!file)
        return SYS_BAD_DESCRIPTOR;
    const FileOperations *operations = file_operations(file);
    uint32_t result = SYS_BAD_DESCRIPTOR;
    if (operations && (read ? operations->read != 0 : operations->write != 0))
        result = transfer(space, registers, operations, read);
    object_release(file);
    return result;
}

void syscall_handler(InterruptFrame *frame)
{
    SavedRegisters *registers = &frame->registers;
    const ProcessAddressSpace *space = process_current_address_space();
    if ((frame->resume.cs & 3u) != 3u || !space) {
        registers->eax = SYS_UNKNOWN_CALL;
        return;
    }

    switch (registers->eax) {
    case SYS_WRITE:
    case SYS_READ:
        registers->eax = descriptor_io(space, registers, registers->eax == SYS_READ);
        return;
    case SYS_EXIT:
        /* EBX holds the exit status. There is currently no waiting parent. */
        process_exit_current();
    default:
        registers->eax = SYS_UNKNOWN_CALL;
    }
}
