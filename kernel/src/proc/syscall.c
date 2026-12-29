/*
 * Dispatch ring-3 file, process, and clock operations through the saved frame.
 * Validate the complete user range before transferring any bytes.
 */
#include "interrupt_frame.h"
#include "process.h"
#include "clock.h"

enum {
    SYS_BAD_ADDRESS = -XNF_EFAULT,
    SYS_UNKNOWN_CALL = -XNF_ENOSYS
};

static int transfer(const ProcessAddressSpace *space, const SavedRegisters *registers,
                    Object *file, const FileOperations *operations, bool read)
{
    uint32_t address = registers->ecx;
    uint32_t size = registers->edx;
    if (size > XNF_IO_MAX)
        return FILE_INVALID;
    if (!size)
        return 0;
    if (!address_space_user_access(space, address, size, read))
        return SYS_BAD_ADDRESS;
    if (!read)
        return operations->write(file, (const uint8_t *)address, size);

    /* The syscall frame, temporary buffer, and owned file reference stay
       live on this process's supervisor stack while it waits for input. */
    uint8_t buffer[XNF_IO_MAX];
    __asm__ volatile ("sti" : : : "memory");
    int count = operations->read(file, buffer, size);
    __asm__ volatile ("cli" : : : "memory");
    if (count > 0)
        kmemcpy_checked((uint8_t *)address, size, buffer, (uint32_t)count);
    return count;
}

static int descriptor_io(FileTable *files, const ProcessAddressSpace *space,
                         const SavedRegisters *registers, bool read)
{
    Object *file = file_table_acquire(files, registers->ebx);
    if (!file)
        return FILE_BAD_DESCRIPTOR;
    const FileOperations *operations = file_operations(file);
    int result = FILE_BAD_DESCRIPTOR;
    if (operations && (read ? operations->read != 0 : operations->write != 0))
        result = transfer(space, registers, file, operations, read);
    object_release(file);
    return result;
}

static int use_path(FileTable *files, const ProcessAddressSpace *space, uint32_t address, uint32_t length,
                    uint32_t call)
{
    char path[FILE_PATH_MAX];
    if (!length || length > sizeof(path))
        return FILE_INVALID;
    if (!address_space_user_access(space, address, length, false))
        return SYS_BAD_ADDRESS;
    kmemcpy_checked(path, sizeof(path), (const char *)address, length);
    /* File lookup scans sectors, and a foreground launch waits on its child. */
    __asm__ volatile ("sti" : : : "memory");
    StringView name = string_view(path, length);
    int result = call == SYS_RUN ? process_run_from_path(name) : file_table_open(files, name, call == SYS_OPENDIR);
    __asm__ volatile ("cli" : : : "memory");
    return result;
}

static int read_time(const ProcessAddressSpace *space, uint32_t address)
{
    uint64_t seconds;
    if (!address_space_user_access(space, address, sizeof(seconds), true))
        return SYS_BAD_ADDRESS;
    if (!clock_realtime_seconds(&seconds))
        return -XNF_EIO;
    kmemcpy_checked((void *)address, sizeof(seconds), &seconds, sizeof(seconds));
    return 0;
}

static int read_volume_name(const ProcessAddressSpace *space, uint32_t index, uint32_t address)
{
    XnfVolumeEntry entry;
    if (!address_space_user_access(space, address, sizeof(entry), true))
        return SYS_BAD_ADDRESS;
    int result = volume_read_name(index, &entry);
    if (result > 0)
        kmemcpy_checked((void *)address, sizeof(entry), &entry, sizeof(entry));
    return result;
}

static int read_dir(FileTable *files, const ProcessAddressSpace *space, uint32_t descriptor, uint32_t address)
{
    Object *file = file_table_acquire(files, descriptor);
    if (!file)
        return FILE_BAD_DESCRIPTOR;
    const FileOperations *ops = file_operations(file);
    int result = FILE_BAD_DESCRIPTOR;
    if (ops && ops->readdir) {
        result = SYS_BAD_ADDRESS;
        XnfDirEntry entry;
        if (address_space_user_access(space, address, sizeof(entry), true)) {
            __asm__ volatile ("sti" : : : "memory");
            result = ops->readdir(file, &entry);
            __asm__ volatile ("cli" : : : "memory");
            if (result > 0)
                kmemcpy_checked((void *)address, sizeof(entry), &entry, sizeof(entry));
        }
    }
    object_release(file);
    return result;
}

static int descriptor_info(FileTable *files, const ProcessAddressSpace *space,
                           const SavedRegisters *registers)
{
    Object *file = file_table_acquire(files, registers->ebx);
    if (!file)
        return FILE_BAD_DESCRIPTOR;
    int result;
    if (registers->eax == SYS_SEEK) {
        __asm__ volatile ("sti" : : : "memory");
        result = file_seek(file, (int)registers->ecx, registers->edx);
        __asm__ volatile ("cli" : : : "memory");
    } else {
        XnfFileStat stat;
        uint32_t address = registers->ecx;
        result = SYS_BAD_ADDRESS;
        if (address_space_user_access(space, address, sizeof(stat), true)) {
            file_stat(file, &stat);
            kmemcpy_checked((void *)address, sizeof(stat), &stat, sizeof(stat));
            result = 0;
        }
    }
    object_release(file);
    return result;
}

void syscall_handler(InterruptFrame *frame)
{
    SavedRegisters *registers = &frame->registers;
    ProcessAddressSpace *space = process_current_address_space();
    FileTable *files = process_current_files();
    if ((frame->resume.cs & 3u) != 3u || !space || !files) {
        registers->eax = SYS_UNKNOWN_CALL;
        return;
    }

    switch (registers->eax) {
    case SYS_WRITE:
    case SYS_READ:
        registers->eax = descriptor_io(files, space, registers, registers->eax == SYS_READ);
        return;
    case SYS_OPEN:
    case SYS_OPENDIR:
    case SYS_RUN:
        registers->eax = use_path(files, space, registers->ebx, registers->ecx, registers->eax);
        return;
    case SYS_TIME:
        registers->eax = read_time(space, registers->ebx);
        return;
    case SYS_READVOL:
        registers->eax = read_volume_name(space, registers->ebx, registers->ecx);
        return;
    case SYS_READDIR:
        registers->eax = read_dir(files, space, registers->ebx, registers->ecx);
        return;
    case SYS_CLOSE:
        registers->eax = file_table_close(files, registers->ebx);
        return;
    case SYS_FSTAT:
    case SYS_SEEK:
        registers->eax = descriptor_info(files, space, registers);
        return;
    case SYS_SBRK: {
        uint32_t previous;
        __asm__ volatile ("sti" : : : "memory");
        bool adjusted = address_space_adjust_break(space, (int)registers->ebx, &previous);
        __asm__ volatile ("cli" : : : "memory");
        registers->eax = adjusted ? previous : (uint32_t)FILE_NO_MEMORY;
        return;
    }
    case SYS_EXIT:
        process_exit_current((uint8_t)registers->ebx);
    default:
        registers->eax = SYS_UNKNOWN_CALL;
    }
}
