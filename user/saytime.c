/* Display the machine's UTC clock with Newlib's time and console interfaces. */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static void put_field(char *field, size_t width, int value)
{
    char digits[5];
    itoa(value, digits, 10);
    size_t count = strlen(digits);
    memcpy(field + width - count, digits, count);
}

int user_main(void)
{
    time_t now = time(NULL);
    struct tm utc;
    if (now == (time_t)-1 || !gmtime_r(&now, &utc)) {
        static const char error[] = "saytime.x: RTC unavailable\n";
        write(2, error, sizeof(error) - 1);
        return 1;
    }
    char line[] = "0000-00-00 00:00:00 UTC\n";
    put_field(line, 4, utc.tm_year + 1900);
    put_field(line + 5, 2, utc.tm_mon + 1);
    put_field(line + 8, 2, utc.tm_mday);
    put_field(line + 11, 2, utc.tm_hour);
    put_field(line + 14, 2, utc.tm_min);
    put_field(line + 17, 2, utc.tm_sec);
    return write(1, line, sizeof(line) - 1) == (int)(sizeof(line) - 1) ? 0 : 1;
}
