/* Expose fresh clock snapshots through the synthetic sys: tree. */
#include "system_volume.h"
#include "clock.h"
#include "rtc.h"

static bool path_equal(StringView path, const char *expected)
{
    uint32_t length = kstrlen(expected);
    if (path.length != length)
        return false;
    for (uint32_t i = 0; i < length; ++i) {
        char c = path.data[i];
        if (c == '\\')
            c = '/';
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        if (c != expected[i])
            return false;
    }
    return true;
}

static void put_pair(uint8_t *digits, uint32_t value)
{
    digits[0] = '0' + value / 10;
    digits[1] = '0' + value % 10;
}

static int rtc_snapshot(VolumeFile *file)
{
    RtcDate date;
    if (!rtc_utc_date(&date))
        return FILE_IO_ERROR;
    static const char pattern[] = "0000-00-00 00:00:00 UTC\n";
    _Static_assert(sizeof(pattern) - 1 <= sizeof(file->snapshot), "RTC snapshot capacity");
    uint8_t *text = file->snapshot;
    file->size = sizeof(pattern) - 1;
    kmemcpy_checked(text, sizeof(file->snapshot), pattern, file->size);
    put_pair(text, date.year / 100);
    put_pair(text + 2, date.year % 100);
    put_pair(text + 5, date.month);
    put_pair(text + 8, date.day);
    put_pair(text + 11, date.hour);
    put_pair(text + 14, date.minute);
    put_pair(text + 17, date.second);
    return 0;
}

static int usec_snapshot(VolumeFile *file)
{
    uint64_t value;
    if (!clock_realtime_us(&value))
        return FILE_IO_ERROR;
    /* Repeated subtraction per place works without 64-bit division on i686. */
    static const uint64_t places[] = {
        10000000000000000000ull, 1000000000000000000ull, 100000000000000000ull,
        10000000000000000ull, 1000000000000000ull, 100000000000000ull,
        10000000000000ull, 1000000000000ull, 100000000000ull, 10000000000ull,
        1000000000u, 100000000u, 10000000u, 1000000u, 100000u, 10000u,
        1000u, 100u, 10u, 1u
    };
    uint32_t length = 0;
    for (uint32_t i = 0; i < sizeof(places) / sizeof(places[0]); ++i) {
        uint8_t digit = '0';
        while (value >= places[i]) {
            value -= places[i];
            ++digit;
        }
        if (digit != '0' || length || places[i] == 1)
            file->snapshot[length++] = digit;
    }
    file->snapshot[length++] = '\n';
    file->size = length;
    return 0;
}

int system_file_open(StringView path, VolumeFile *file)
{
    if (path_equal(path, "clock/rtc"))
        return rtc_snapshot(file);
    if (path_equal(path, "clock/usec"))
        return usec_snapshot(file);
    return !path.length || path_equal(path, "clock") ? FILE_INVALID : FILE_NOT_FOUND;
}

int system_dir_open(StringView path, VolumeDirectory *directory)
{
    directory->system.clock = path_equal(path, "clock") || path_equal(path, "clock/");
    directory->system.index = 0;
    if (!path.length || directory->system.clock)
        return 0;
    return path_equal(path, "clock/rtc") || path_equal(path, "clock/usec") ? FILE_INVALID : FILE_NOT_FOUND;
}

int system_dir_read(VolumeDirectory *directory, XnfDirEntry *entry)
{
    static const XnfDirEntry root[] = {{"clock", 1}};
    static const XnfDirEntry clock[] = {{"rtc", 0}, {"usec", 0}};
    const XnfDirEntry *entries = directory->system.clock ? clock : root;
    uint32_t count = directory->system.clock ? sizeof(clock) / sizeof(clock[0]) : sizeof(root) / sizeof(root[0]);
    if (directory->system.index >= count)
        return 0;
    *entry = entries[directory->system.index++];
    return 1;
}
