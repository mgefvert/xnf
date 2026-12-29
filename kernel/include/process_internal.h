/*
 * Process ownership shared by the loader and scheduler. A user thread holds
 * one Process reference for as long as it can be scheduled.
 */
#ifndef XNF_PROCESS_INTERNAL_H
#define XNF_PROCESS_INTERNAL_H

#include "process.h"
#include "scheduler.h"

typedef struct Process {
    Object *object;               /* Header for the owning reference. */
    ProcessAddressSpace space;
    FileTable files;
} Process;

/* Return one owned reference to a fully initialized, inactive process. */
Process *process_create(const ProcessLoadImage *image);
typedef struct ProcessCompletion {
    WaitQueue waiters;
    bool done;
    uint8_t status;
} ProcessCompletion;

/* Completion, when supplied, lives on the waiting caller's supervisor stack. */
bool process_start_image(const ProcessLoadImage *image, ProcessCompletion *completion);
int process_wait_completion(ProcessCompletion *completion);

/* Release the reference after switching away from the process directory. */
void process_release(Process *process);

#endif
