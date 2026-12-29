/*
 * Build and release a private user address space for a kernel-resident image.
 * The owner supplies a descriptor and controls when its directory can run.
 */
#ifndef XNF_ADDRESS_SPACE_H
#define XNF_ADDRESS_SPACE_H

#include <stdbool.h>
#include "process_image.h"

typedef struct ProcessAddressSpace {
    uint32_t directory_physical; /* CR3 value while this address space runs. */
    uint32_t entry;
    uint32_t stack_top;          /* Initial ESP, just above a writable page. */
    uint32_t *directory;         /* Owned VMM allocation base, supervisor alias. */
    uint32_t heap_base;
    uint32_t heap_break;
    void **heap_aliases;         /* One VMM page of owned, single-page aliases. */
} ProcessAddressSpace;

/* Use a zero-initialized descriptor in normal context after VMM startup.
   The caller exclusively owns it and may transfer that ownership while inactive.
   Failure leaves it unchanged. This prepares mappings without activating them. */
bool address_space_create(ProcessAddressSpace *space, const ProcessImage *image);
bool address_space_load(ProcessAddressSpace *space, const ProcessLoadImage *image);

/* Resize the current process heap. On failure leave the break and mappings intact. */
bool address_space_adjust_break(ProcessAddressSpace *space, int increment, uint32_t *previous);

/* Check every page in a user range without touching its contents. Pass
   writable for a kernel-to-user copy. The caller keeps the mappings stable. */
bool address_space_user_access(const ProcessAddressSpace *space, uint32_t address, uint32_t size,
                               bool writable);

/* After removing all runnable references and switching away, release the
   backing pages and clear the descriptor. Reject an empty or active space. */
bool address_space_destroy(ProcessAddressSpace *space);

#endif
