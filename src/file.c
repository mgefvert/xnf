/*
 * Descriptor tables own typed open files. Each regular open pins its volume
 * and tracks its own position; console opens share the terminal.
 */
#include "file.h"
#include "terminal.h"

typedef struct OpenFile {
    const FileOperations *operations;
    union {
        VolumeFile volume_file;
        VolumeDirectory directory;
    };
} OpenFile;

static void destroy_file(void *body)
{
    OpenFile *file = body;
    if (file->operations && file->operations->readdir)
        object_release(file->directory.volume);
    else
        object_release(file->volume_file.volume);
}

static const ObjectType open_file_type = {"Open file", sizeof(OpenFile), destroy_file};

static int read_terminal(Object *file, uint8_t *buffer, uint32_t size)
{
    (void)file;
    uint32_t count = terminal_read(buffer, size);
    return count ? (int)count : FILE_NO_DEVICE;
}

static int write_terminal(Object *file, const uint8_t *buffer, uint32_t size)
{
    (void)file;
    return (int)terminal_write(buffer, size);
}

static int read_volume(Object *object, uint8_t *buffer, uint32_t size)
{
    OpenFile *file = object_body(object, &open_file_type);
    return volume_read(&file->volume_file, buffer, size);
}

static int read_directory(Object *object, XnfDirEntry *entry)
{
    OpenFile *file = object_body(object, &open_file_type);
    return volume_readdir(&file->directory, entry);
}

static const FileOperations input = {.read = read_terminal};
static const FileOperations output = {.write = write_terminal};
static const FileOperations regular = {.read = read_volume};
static const FileOperations directory_ops = {.readdir = read_directory};

bool file_table_init_console(FileTable *table)
{
    static const FileOperations *const defaults[FILE_STANDARD_COUNT] = {
        [FILE_STDIN] = &input,
        [FILE_STDOUT] = &output,
        [FILE_STDERR] = &output
    };
    for (uint32_t i = 0; i < FILE_STANDARD_COUNT; ++i) {
        if (object_create(&open_file_type, &table->entries[i]) != OBJECT_OK) {
            file_table_release(table);
            return false;
        }
        OpenFile *file = object_body(table->entries[i], &open_file_type);
        file->operations = defaults[i];
    }
    return true;
}

int file_table_open(FileTable *table, StringView path, bool directory)
{
    uint32_t descriptor = 0;
    while (descriptor < FILE_DESCRIPTOR_COUNT && table->entries[descriptor])
        ++descriptor;
    if (descriptor == FILE_DESCRIPTOR_COUNT)
        return FILE_TABLE_FULL;

    Object *object;
    if (object_create(&open_file_type, &object) != OBJECT_OK)
        return FILE_NO_MEMORY;
    OpenFile *file = object_body(object, &open_file_type);
    file->operations = directory ? &directory_ops : &regular;
    int result = directory ? volume_opendir(path, &file->directory) : volume_open(path, &file->volume_file);
    if (result < 0) {
        object_release(object);
        return result;
    }
    table->entries[descriptor] = object;
    return (int)descriptor;
}

int file_table_close(FileTable *table, uint32_t descriptor)
{
    if (descriptor >= FILE_DESCRIPTOR_COUNT || !table->entries[descriptor])
        return FILE_BAD_DESCRIPTOR;
    Object *file = table->entries[descriptor];
    table->entries[descriptor] = 0;
    object_release(file);
    return 0;
}

void file_table_release(FileTable *table)
{
    for (uint32_t i = 0; i < FILE_DESCRIPTOR_COUNT; ++i) {
        Object *file = table->entries[i];
        table->entries[i] = 0;
        object_release(file);
    }
}

Object *file_table_acquire(const FileTable *table, uint32_t descriptor)
{
    if (descriptor >= FILE_DESCRIPTOR_COUNT)
        return 0;
    Object *file = table->entries[descriptor];
    return file && object_retain(file) == OBJECT_OK ? file : 0;
}

const FileOperations *file_operations(Object *file)
{
    const OpenFile *body = object_body(file, &open_file_type);
    return body ? body->operations : 0;
}

void file_stat(Object *object, XnfFileStat *stat)
{
    const OpenFile *file = object_body(object, &open_file_type);
    const FileOperations *ops = file->operations;
    if (ops == &regular)
        *stat = (XnfFileStat){XNF_FILE_REGULAR, file->volume_file.size};
    else
        *stat = (XnfFileStat){ops == &directory_ops ? XNF_FILE_DIRECTORY : XNF_FILE_TERMINAL, 0};
}

int file_seek(Object *object, int offset, uint32_t origin)
{
    OpenFile *file = object_body(object, &open_file_type);
    return file->operations == &regular ? volume_seek(&file->volume_file, offset, origin) : FILE_NOT_SEEKABLE;
}
