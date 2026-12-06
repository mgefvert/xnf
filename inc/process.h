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

/* Borrow the running process's address space for a kernel operation. */
const ProcessAddressSpace *process_current_address_space(void);

/* Acquire a descriptor reference from the running process. */
Object *process_acquire_file(uint32_t descriptor);

/* Leave the current user process permanently. Idle reclaims its resources. */
void process_exit_current(void) __attribute__((noreturn));

#endif
