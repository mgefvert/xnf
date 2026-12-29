/*
 * PS/2 keyboard input for the console. IRQ1 buffers scancodes for thread reads.
 */
#ifndef XNF_KEYBOARD_H
#define XNF_KEYBOARD_H

#include <stdbool.h>
#include "types.h"

/* Initialize the first PS/2 port during boot with IRQs masked. */
bool keyboard_init(void);
bool keyboard_is_ready(void);

/* Wait for at least one decoded byte, then take up to capacity. Requires
   enabled IRQs and normal schedulable context. Zero means unavailable. */
uint32_t keyboard_read(uint8_t *bytes, uint32_t capacity);

#endif
