/* Read the PC CMOS clock as whole UTC seconds since the Unix epoch. */
#ifndef XNF_RTC_H
#define XNF_RTC_H

#include <stdbool.h>
#include "types.h"

bool rtc_utc_seconds(uint64_t *seconds);

#endif
