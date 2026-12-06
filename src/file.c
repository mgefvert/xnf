/*
 * Standard console opens share the boot-lifetime terminal.
 * Each descriptor owns a typed open-file object with its permitted operations.
 */
#include "file.h"
#include "terminal.h"

typedef struct OpenFile {
    const FileOperations *operations;
} OpenFile;

static const ObjectType open_file_type = {"Open file", sizeof(OpenFile), 0};

static const FileOperations input = {.read = terminal_read};
static const FileOperations output = {.write = terminal_write};

bool file_table_init_console(FileTable *table)
{
    static const FileOperations *const defaults[FILE_DESCRIPTOR_COUNT] = {
        [FILE_STDIN] = &input,
        [FILE_STDOUT] = &output,
        [FILE_STDERR] = &output
    };
    for (uint32_t i = 0; i < FILE_DESCRIPTOR_COUNT; ++i) {
        if (object_create(&open_file_type, &table->entries[i]) != OBJECT_OK) {
            file_table_release(table);
            return false;
        }
        OpenFile *file = object_body(table->entries[i], &open_file_type);
        file->operations = defaults[i];
    }
    return true;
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
