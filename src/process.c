/*
 * Object Manager ownership of user address spaces and descriptor tables.
 * The destructor also unwinds partially initialized processes.
 */
#include "process_internal.h"
#include "panic.h"

static void release_address_space(ProcessAddressSpace *space)
{
    if (!address_space_destroy(space))
        kernel_panic("Process", "address space reclamation failed");
}

static void destroy_process(void *body)
{
    Process *process = body;
    file_table_release(&process->files);
    if (process->space.directory)
        release_address_space(&process->space);
}

static const ObjectType process_type = {"Process", sizeof(Process), destroy_process};

Process *process_create(const ProcessLoadImage *image)
{
    /* Reserve the page-sized resources before growing the heap. This lets
       the heap fall back to one page under tight physical memory. */
    ProcessAddressSpace space = {0};
    if (!address_space_load(&space, image))
        return 0;

    Object *object;
    if (object_create(&process_type, &object) != OBJECT_OK) {
        release_address_space(&space);
        return 0;
    }

    Process *process = object_body(object, &process_type);
    process->object = object;
    process->space = space;       /* Transfer the inactive directory's ownership. */
    if (!file_table_init_console(&process->files)) {
        process_release(process);
        return 0;
    }
    return process;
}

void process_release(Process *process)
{
    if (process)
        object_release(process->object);
}
