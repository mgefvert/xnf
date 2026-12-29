/* Keep PIT elapsed time separate from the UTC anchor sampled from CMOS. */
#include "clock.h"
#include "irq.h"
#include "rtc.h"
#include "scheduler.h"

enum {
    PIT_HZ = 1193182,
    US_PER_SECOND = 1000000,
    TICK_US = (XNF_PIT_DIVISOR * 1000000ull) / PIT_HZ,
    TICK_FRACTION = (XNF_PIT_DIVISOR * 1000000ull) % PIT_HZ,
    RESYNC_TICKS = 6000
};

typedef struct ClockSample {
    uint64_t seconds;
    uint32_t usec;
} ClockSample;

static ClockSample elapsed, anchor;
static uint64_t anchor_utc;
static uint32_t fraction;
static bool synchronized;

void clock_tick(void)
{
    /* Carry the fractional microseconds discarded by integer division. */
    fraction += TICK_FRACTION;
    elapsed.usec += TICK_US;
    if (fraction >= PIT_HZ) {
        fraction -= PIT_HZ;
        ++elapsed.usec;
    }
    if (elapsed.usec >= US_PER_SECOND) {
        elapsed.usec -= US_PER_SECOND;
        ++elapsed.seconds;
    }
}

/* Called with IRQs masked so i686 cannot tear a 64-bit sample. */
static ClockSample wall_time(void)
{
    ClockSample wall = {anchor_utc + elapsed.seconds - anchor.seconds,
                        elapsed.usec + US_PER_SECOND - anchor.usec};
    if (wall.usec < US_PER_SECOND)
        --wall.seconds;
    else
        wall.usec -= US_PER_SECOND;
    return wall;
}

void clock_resync(void)
{
    uint64_t utc;
    if (!rtc_utc_seconds(&utc))
        return;
    uint32_t flags = irq_save();
    uint64_t current = wall_time().seconds;
    uint64_t difference = utc > current ? utc - current : current - utc;
    /* CMOS has whole-second precision. Ignore a one-second disagreement. */
    if (!synchronized || difference > 1) {
        anchor = elapsed;
        anchor_utc = utc;
        synchronized = true;
    }
    irq_restore(flags);
}

void clock_resync_worker(void)
{
    while (scheduler_sleep(RESYNC_TICKS))
        clock_resync();
}

uint64_t clock_monotonic_us(void)
{
    uint32_t flags = irq_save();
    ClockSample sample = elapsed;
    irq_restore(flags);
    return sample.seconds * US_PER_SECOND + sample.usec;
}

static bool snapshot_realtime(ClockSample *sample)
{
    uint32_t flags = irq_save();
    bool valid = synchronized;
    if (valid)
        *sample = wall_time();
    irq_restore(flags);
    return valid;
}

bool clock_realtime_us(uint64_t *value)
{
    ClockSample sample;
    if (!snapshot_realtime(&sample))
        return false;
    *value = sample.seconds * US_PER_SECOND + sample.usec;
    return true;
}

bool clock_realtime_seconds(uint64_t *value)
{
    ClockSample sample;
    if (!snapshot_realtime(&sample))
        return false;
    *value = sample.seconds;
    return true;
}
