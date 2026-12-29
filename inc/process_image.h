/*
 * Describe a kernel-resident source image for process startup.
 * The loader will copy the bytes into the process's read-only text segment.
 */
#ifndef XNF_PROCESS_IMAGE_H
#define XNF_PROCESS_IMAGE_H

#include "types.h"
#include <stdbool.h>

typedef struct ProcessImage {
    uint32_t entry;
    uint32_t text_address;
    const uint8_t *text_bytes;
    uint32_t text_size;
} ProcessImage;

typedef struct ProcessSegment {
    uint32_t address;
    const uint8_t *bytes;
    uint32_t file_size;
    uint32_t memory_size;
    bool writable;
} ProcessSegment;

typedef struct ProcessLoadImage {
    uint32_t entry;
    const ProcessSegment *segments;
    uint32_t count;
} ProcessLoadImage;

/* Adapt the built-in text-only ABI without changing its assembly layout. */
static inline ProcessSegment process_text_segment(const ProcessImage *image)
{
    return (ProcessSegment){image->text_address, image->text_bytes,
                            image->text_size, image->text_size, false};
}

extern const ProcessImage builtin_hello_image;

#endif
