/*
 * Create a schedulable ring-3 context from a kernel-resident program image.
 */
#ifndef XNF_PROCESS_H
#define XNF_PROCESS_H

#include "address_space.h"
#include "file.h"

/* Call in normal kernel context after scheduler startup. On success the
   Process owns a private address space and the standard console descriptors.
   Its single user thread owns the worker slot, kernel stack, and Process reference.
   It can run before this call returns. Failure publishes no process. */
bool start_process(const ProcessImage *image);
bool start_process_from_path(StringView path);
/* Run a foreground child with standard terminal descriptors. Return its
   exit status, or a negative XNF error if it could not be started. */
int process_run_from_path(StringView path);

/* Borrow the running process's address space for a kernel operation. */
ProcessAddressSpace *process_current_address_space(void);

/* Borrow the running process's descriptor table. Only its thread uses it. */
FileTable *process_current_files(void);

/* Leave the current user process permanently. Idle reclaims its resources. */
void process_exit_current(uint8_t status) __attribute__((noreturn));

#endif
