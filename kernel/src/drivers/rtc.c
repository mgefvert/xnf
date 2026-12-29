/* Read a stable calendar snapshot from the PC's MC146818-compatible RTC. */
#include "rtc.h"
#include "helpers.h"
#include "irq.h"

enum {
    CMOS_INDEX = 0x70, CMOS_DATA = 0x71,
    RTC_STATUS_A = 0x0a, RTC_STATUS_B = 0x0b, RTC_STATUS_D = 0x0d,
    RTC_UPDATING = 0x80, RTC_PM = 0x80, RTC_VALID = 0x80,
    RTC_BINARY = 0x04, RTC_24_HOUR = 0x02,
    RTC_RETRIES = 4096
};

typedef struct RtcSample {
    uint8_t seconds, minutes, hours, day, month, year, century, mode;
} RtcSample;

static uint8_t cmos_read(uint8_t index)
{
    uint8_t value;
    /* Index bit 7 stays clear to leave NMI delivery enabled. */
    __asm__ volatile ("outb %0, %1" : : "a"(index), "Nd"((uint16_t)CMOS_INDEX));
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"((uint16_t)CMOS_DATA));
    return value;
}

static bool read_sample(RtcSample *sample)
{
    uint32_t flags = irq_save();
    if (cmos_read(RTC_STATUS_A) & RTC_UPDATING) {
        irq_restore(flags);
        return false;
    }
    sample->seconds = cmos_read(0x00);
    sample->minutes = cmos_read(0x02);
    sample->hours = cmos_read(0x04);
    sample->day = cmos_read(0x07);
    sample->month = cmos_read(0x08);
    sample->year = cmos_read(0x09);
    sample->century = cmos_read(0x32);   /* PC BIOS convention, optional. */
    sample->mode = cmos_read(RTC_STATUS_B);
    bool stable = (cmos_read(RTC_STATUS_D) & RTC_VALID) &&
                  !(cmos_read(RTC_STATUS_A) & RTC_UPDATING);
    irq_restore(flags);
    return stable;
}

static int decode(uint8_t raw, bool binary)
{
    if (binary)
        return raw;
    if ((raw & 0x0f) > 9 || (raw >> 4) > 9)
        return -1;
    return (raw >> 4) * 10 + (raw & 0x0f);
}

static bool leap_year(uint32_t year)
{
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

static uint32_t leap_years_through(uint32_t year)
{
    return year / 4 - year / 100 + year / 400;
}

static uint32_t days_in_month(uint32_t month, uint32_t year)
{
    static const uint8_t month_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return month_days[month - 1] + (month == 2 && leap_year(year));
}

static bool decode_date(const RtcSample *sample, RtcDate *date)
{
    const bool binary = sample->mode & RTC_BINARY;
    int second = decode(sample->seconds, binary), minute = decode(sample->minutes, binary);
    int hour = decode(sample->hours & ~RTC_PM, binary), day = decode(sample->day, binary);
    int month = decode(sample->month, binary), year = decode(sample->year, binary);
    int century = decode(sample->century, binary);
    if (second < 0 || second > 59 || minute < 0 || minute > 59 ||
        month < 1 || month > 12 || year < 0 || year > 99)
        return false;
    if (sample->mode & RTC_24_HOUR) {
        if (hour < 0 || hour > 23 || (sample->hours & RTC_PM))
            return false;
    } else {
        if (hour < 1 || hour > 12)
            return false;
        hour = hour % 12 + ((sample->hours & RTC_PM) ? 12 : 0);
    }
    /* Without a century byte interpret the two-digit year in 1970–2069. */
    year += century >= 19 && century <= 99 ? century * 100 : (year >= 70 ? 1900 : 2000);
    if (year < 1970 || day < 1 || (uint32_t)day > days_in_month(month, year))
        return false;
    *date = (RtcDate){year, month, day, hour, minute, second};
    return true;
}

bool rtc_utc_date(RtcDate *date)
{
    /* Two matching samples reject a rollover that slips between UIP checks.
       Limit retries so an absent or stuck clock cannot hang a caller. */
    for (uint32_t i = 0; i < RTC_RETRIES; ++i) {
        RtcSample first, next;
        if (read_sample(&first) && read_sample(&next) && !kmemcmp(&first, &next, sizeof(first)))
            return decode_date(&next, date);
    }
    return false;
}

bool rtc_utc_seconds(uint64_t *seconds)
{
    RtcDate date;
    if (!rtc_utc_date(&date))
        return false;
    uint32_t days = (date.year - 1970) * 365u +
                    leap_years_through(date.year - 1) - leap_years_through(1969);
    for (uint32_t month = 1; month < date.month; ++month)
        days += days_in_month(month, date.year);
    days += date.day - 1;
    *seconds = (uint64_t)days * 86400u + date.hour * 3600u + date.minute * 60u + date.second;
    return true;
}
