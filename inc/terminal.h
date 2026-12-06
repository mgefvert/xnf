/*
 * Boot-lifetime console terminal. Its input worker edits and commits lines.
 */
#ifndef XNF_TERMINAL_H
#define XNF_TERMINAL_H

#include <stdbool.h>
#include "types.h"

/* Start after scheduler and keyboard initialization, with IRQs enabled. */
bool terminal_start(void);

/* Read from one completed line, including its newline if it fits.
   A short read leaves the rest queued. Zero means input is unavailable. */
uint32_t terminal_read(uint8_t *bytes, uint32_t capacity);
uint32_t terminal_write(const uint8_t *bytes, uint32_t size);

#endif
