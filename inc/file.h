/*
 * Object-backed open files and the descriptors owned by one user process.
 */
#ifndef XNF_FILE_H
#define XNF_FILE_H

#include "volume.h"

enum {
    FILE_STDIN = 0,
    FILE_STDOUT = 1,
    FILE_STDERR = 2,
    FILE_STANDARD_COUNT = 3,
    FILE_DESCRIPTOR_COUNT = 16
};

typedef struct FileOperations {
    int (*read)(Object *file, uint8_t *buffer, uint32_t size);
    int (*write)(Object *file, const uint8_t *buffer, uint32_t size);
    int (*readdir)(Object *file, XnfDirEntry *entry);
} FileOperations;

typedef struct FileTable {
    Object *entries[FILE_DESCRIPTOR_COUNT];
} FileTable;

/* Install standard descriptors into an empty, privately owned table. */
bool file_table_init_console(FileTable *table);
void file_table_release(FileTable *table);
int file_table_open(FileTable *table, StringView path, bool directory);
int file_table_close(FileTable *table, uint32_t descriptor);

/* Return an owned reference or null. The caller keeps the table stable. */
Object *file_table_acquire(const FileTable *table, uint32_t descriptor);

/* Borrow the immutable operations while holding a reference to the file. */
const FileOperations *file_operations(Object *file);
void file_stat(Object *file, XnfFileStat *stat);
int file_seek(Object *file, int offset, uint32_t origin);

#endif
