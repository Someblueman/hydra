#ifndef HYDRA_FLEET_SCHEDULE_SCHEDULE_H
#define HYDRA_FLEET_SCHEDULE_SCHEDULE_H
#include "fleet/fleet.h"
#include "fleet/state/records.h"
#include "fleet/support/caller.h"
#include <stdint.h>
#include <time.h>

/* Schedules: work that a timer of this computer submits. Hydra has no daemon:
 * the user installs an entry for cron, systemd or launchd, or has Hydra do it,
 * and each time it runs `hydra schedule run-now <name>`. A firing is known by
 * the slot it is for, so a timer that fires twice submits once.
 *
 *   schedules/<name>/                   manifest.json, one file per value
 *   schedules/<name>/firings/<token>/   slot, trigger, state, what it started */
struct schedule {
    struct f_caller by;
    char root[F_PATH], name[F_RECORD_NAME], directory[F_PATH];
};
/* Which schedule; refuses when there is none of that name. */
HYDRA_MUST_USE bool schedule_find(struct schedule *schedule, const char *name);
HYDRA_MUST_USE bool schedule_lock(const struct schedule *schedule);
void schedule_unlock(const struct schedule *schedule);
HYDRA_MUST_USE bool schedule_event(const struct schedule *schedule, const char *type, const char *format, ...) HYDRA_PRINTF(3, 4);

/* A cadence: a number of minutes, hours or days. Minutes divide the hour and
 * hours the day, so that every kind of timer can say the same. */
struct cadence { int64_t count, seconds; char unit; };
HYDRA_MUST_USE bool cadence_read(const char *text, struct cadence *cadence);

/* fire.c */
/* How far the local clock is ahead of UTC, in seconds. */
int64_t schedule_zone(time_t when);
/* The start of the slot a time falls in. Timers fire on the local clock, so a
 * cadence of two hours or more is counted on that clock: when daylight saving
 * moves it, "every day at midnight" stays one slot a day. */
int64_t schedule_slot(int64_t when, int64_t interval, int64_t zone);
/* How many slots passed unfired since the last one, and how many of them are
 * fired now. */
struct missed { int64_t detected, caught_up, skipped; };
struct missed schedule_missed(int64_t last, int64_t slot, int64_t interval, bool catch_up, int64_t limit);
/* Submits what is due and prints it. token NULL: this slot, and what was
 * missed as far as the schedule catches up. */
int schedule_fire(struct schedule *schedule, const char *token);
void schedule_print_firing(const char *firings, const char *token);

/* timer.c */
struct timer { char name[F_RECORD_NAME], repository[F_PATH]; const char *home, *binary; char *every, *path; bool reboot; struct cadence cadence; };
extern const char *const timer_formats[]; /* crontab, systemd, launchd, all, default */
/* Keeps the PATH that the timer will use: this process's. */
HYDRA_MUST_USE bool timer_keep_path(const struct schedule *schedule);
/* Refuses paths that an entry cannot quote. Free it in every case. */
HYDRA_MUST_USE bool timer_load(const struct schedule *schedule, struct timer *timer);
void timer_free(struct timer *timer);
/* The entry as its host takes it. */
void timer_crontab(struct hydra_text *text, const struct timer *timer);
void timer_systemd(struct hydra_text *text, const struct timer *timer);
void timer_systemd_service(struct hydra_text *text, const struct timer *timer);
void timer_launchd(struct hydra_text *text, const struct timer *timer);
/* The entry as it is shown, to free; NULL for another format. */
char *timer_text(const struct timer *timer, const char *format);

/* install.c; both need the schedule's lock. */
/* The kind of timer this computer has. */
const char *timer_usual(void);
/* Replaces the entry that the schedule had. */
HYDRA_MUST_USE bool timer_install(const struct schedule *schedule, const char *format);
/* Removes the entry that Hydra installed, if any. */
HYDRA_MUST_USE bool timer_uninstall(const struct schedule *schedule);

/* show.c */
void schedule_print_status(const struct schedule *schedule); /* the data of a JSON answer */
bool schedule_show_timers(const struct schedule *schedule, const char *format);
bool schedule_show_status(const struct schedule *schedule, const char *format);
int schedule_list(struct schedule *schedule);

int schedule_command(int argc, char **argv);
#endif
