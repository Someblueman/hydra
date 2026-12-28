#define _XOPEN_SOURCE 700
#include "fleet/schedule/schedule.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
const char *f_home, *f_hydra;

#define DAY 86400

/* The slot of a time on a clock that is zone seconds ahead of UTC. */
static int64_t day(int64_t when, int64_t zone) { return schedule_slot(when, DAY, zone); }

/* Midnight in London on 28, 29 and 30 March 2027, and noon on the last day:
 * the clocks went forward on the 28th. */
static void each_local_midnight_is_a_day(void) {
    int64_t first = day(1806192003, 0), second = day(1806274803, 3600), third = day(1806361203, 3600);
    assert(first < second && second < third);
    assert(day(1806404400, 3600) == third);
    assert(!schedule_missed(first, second, DAY, true, 4).detected && !schedule_missed(second, third, DAY, true, 4).detected);
}
static void west_of_greenwich_with_half_hours(void) {
    int64_t first = day(1806467400, -12600);
    assert(day(1806500000, -9000) == first && day(1806550200, -9000) > first);
}
/* Short cadences are the same on every clock. */
static void minutes_ignore_the_zone(void) {
    assert(schedule_slot(1806192003, 900, 3600) == schedule_slot(1806192003, 900, 0));
    assert(schedule_slot(1806192003, 3600, 1800) == schedule_slot(1806192003, 3600, 0));
}
static void zone_is_read_from_the_clock(void) {
    assert(!setenv("TZ", "XXX3:30", 1)); tzset();
    assert(schedule_zone(1806467400) == -12600);
    assert(!setenv("TZ", "XXX-5:45", 1)); tzset();
    assert(schedule_zone(1806467400) == 20700);
}
static void missed_slots_are_counted(void) {
    struct missed m = schedule_missed(1000 * 3600, 1005 * 3600, 3600, true, 2);
    assert(m.detected == 4 && m.caught_up == 2 && m.skipped == 2);
    m = schedule_missed(1000 * 3600, 1005 * 3600, 3600, false, 2);
    assert(m.detected == 4 && !m.caught_up && m.skipped == 4);
    assert(!schedule_missed(0, 1005 * 3600, 3600, true, 2).detected);
    assert(!schedule_missed(1006 * 3600, 1005 * 3600, 3600, true, 2).detected);
}
static void cadences(void) {
    static const char *const good[] = {"1m", "30m", "1h", "12h", "1d", "28d"}, *const bad[] = {"", "m", "0m", "7m", "60m", "5h", "24h", "29d", "15", "15mm", "15s", "-1m", "99999m"};
    struct cadence cadence;
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) assert(cadence_read(good[i], &cadence));
    assert(cadence.seconds == 28 * DAY && cadence.unit == 'd');
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) assert(!cadence_read(bad[i], &cadence));
}
int main(void) {
    each_local_midnight_is_a_day(); west_of_greenwich_with_half_hours(); minutes_ignore_the_zone(); zone_is_read_from_the_clock(); missed_slots_are_counted(); cadences();
    puts("schedule slots: passed");
    return 0;
}
