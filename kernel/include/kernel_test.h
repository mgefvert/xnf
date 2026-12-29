/*
 * Entry points supplied only by the optional kernel test build.
 * Keeping test declarations separate prevents tests becoming normal allocator APIs.
 */

#ifndef XNF_KERNEL_TEST_H
#define XNF_KERNEL_TEST_H

#include "types.h"
#include "process_image.h"

/* Present only in builds configured with -DXNF_BUILD_TESTS=ON. */
extern const ProcessImage hello_test_image;
void display_e820_map(void);
void memblock_dump(void);
void pmm_self_test(void);
void vmm_self_test(void);
void kheap_self_test(void);
void helpers_self_test(void);
void object_self_test(void);
/* Test-only producer invoked by IRQ0 in the wait-queue fixture. */
void scheduler_test_wait_tick(void);
/* Test-only saturation fixture; never use to manage real references. */
struct Object;
void object_test_force_references(struct Object *object, uint32_t references);

#endif
