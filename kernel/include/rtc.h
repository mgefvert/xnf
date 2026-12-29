/* Read a validated UTC calendar or epoch timestamp from the PC CMOS clock. */
#ifndef XNF_RTC_H
#define XNF_RTC_H

#include <stdbool.h>
#include "types.h"

typedef struct RtcDate {
    uint16_t year;
    uint8_t month, day, hour, minute, second;
} RtcDate;

bool rtc_utc_date(RtcDate *date);
bool rtc_utc_seconds(uint64_t *seconds);

#endif
