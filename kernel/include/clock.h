/* PIT-driven kernel time and RTC synchronization. */
#ifndef XNF_CLOCK_H
#define XNF_CLOCK_H

#include <stdbool.h>
#include "types.h"

void clock_resync(void);
void clock_resync_worker(void);
void clock_tick(void);
uint64_t clock_monotonic_us(void);
bool clock_realtime_us(uint64_t *value);
bool clock_realtime_seconds(uint64_t *value);

#endif
