/*
 * Describe a kernel-resident source image for process startup.
 * The loader will copy the bytes into the process's read-only text segment.
 */
#ifndef XNF_PROCESS_IMAGE_H
#define XNF_PROCESS_IMAGE_H

#include "types.h"

typedef struct ProcessImage {
    uint32_t entry;
    uint32_t text_address;
    const uint8_t *text_bytes;
    uint32_t text_size;
} ProcessImage;

extern const ProcessImage builtin_hello_image;

#endif
