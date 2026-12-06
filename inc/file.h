/*
 * Object-backed open files and the descriptors owned by one user process.
 */
#ifndef XNF_FILE_H
#define XNF_FILE_H

#include "object.h"

enum {
    FILE_STDIN = 0,
    FILE_STDOUT = 1,
    FILE_STDERR = 2,
    FILE_DESCRIPTOR_COUNT = 3
};

typedef struct FileOperations {
    uint32_t (*read)(uint8_t *buffer, uint32_t size);
    uint32_t (*write)(const uint8_t *buffer, uint32_t size);
} FileOperations;

typedef struct FileTable {
    Object *entries[FILE_DESCRIPTOR_COUNT];
} FileTable;

/* Install standard descriptors into an empty, privately owned table. */
bool file_table_init_console(FileTable *table);
void file_table_release(FileTable *table);

/* Return an owned reference or null. The caller keeps the table stable. */
Object *file_table_acquire(const FileTable *table, uint32_t descriptor);

/* Borrow the immutable operations while holding a reference to the file. */
const FileOperations *file_operations(Object *file);

#endif
