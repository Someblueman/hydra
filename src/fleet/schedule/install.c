#include "fleet/schedule/schedule.h"
#include "fleet/state/heads.h"
#include "fleet/state/locks.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* Puts the entry of a schedule in place, or takes it away, only when the user
 * asks. timer-installed in the record names the kind of entry. */
#define SECONDS 30U
#define CRONTAB_LIMIT (4U * 1024U * 1024U)

static bool quietly(char *const argv[]) {
    struct f_capture cap = {0}; bool done = !f_run(argv, NULL, 0, SECONDS, &cap) && !cap.status;
    f_capture_free(&cap);
    return done;
}
static bool systemctl(const char *action, const char *option, const char *unit) {
    char *argv[6] = {(char *)"systemctl", (char *)"--user", (char *)action}; size_t at = 3;
    if (option) argv[at++] = (char *)option;
    if (unit) argv[at] = (char *)unit;
    return quietly(argv);
}
const char *timer_usual(void) {
    char *argv[] = {(char *)"uname", (char *)"-s", NULL}, *system = f_answer_line(argv); bool mac = system && !strcmp(system, "Darwin");
    free(system);
    return mac ? "launchd" : systemctl("show-environment", NULL, NULL) ? "systemd" : "crontab";
}

/* The files of an entry; service is "" for launchd. */
struct unit { char name[160], file[F_PATH], service[F_PATH]; };
static bool unit_of(const struct timer *timer, const char *format, struct unit *unit) {
    const char *home = getenv("HOME"), *config = getenv("XDG_CONFIG_HOME"); char directory[F_PATH];
    *unit = (struct unit){.name = ""};
    if (!home) return false;
    if (!strcmp(format, "launchd")) return !f_format(unit->name, sizeof(unit->name), "com.hydra.schedule.%s", timer->name) && !f_format(unit->file, F_PATH, "%s/Library/LaunchAgents/%s.plist", home, unit->name);
    if (config && *config ? f_copy(directory, sizeof(directory), config) : f_path(directory, sizeof(directory), home, ".config")) return false;
    return !f_format(unit->name, sizeof(unit->name), "hydra-schedule-%s.timer", timer->name) && !f_format(unit->file, F_PATH, "%s/systemd/user/%s", directory, unit->name) &&
        !f_format(unit->service, F_PATH, "%s/systemd/user/hydra-schedule-%s.service", directory, timer->name);
}
static bool has_line(const char *text, const char *before, const char *value, const char *after) {
    char line[F_PATH + 64]; const char *at; size_t length;
    if (f_format(line, sizeof(line), "%s%s%s\n", before, value, after)) return false;
    length = strlen(line);
    for (at = strstr(text, line); at; at = strstr(at + length, line)) if (at == text || at[-1] == '\n') return true;
    return false;
}
/* Whether the entry in the files, if any, is this schedule's. Timers are
 * named after the schedule, and another project may use the same name. */
static bool owned(const struct timer *timer, const struct unit *unit) {
    const char *file = *unit->service ? unit->service : unit->file; char *text; bool ours;
    if (f_present(file) == F_MISSING) return true;
    if (!(text = f_read(file, 65536))) return false;
    ours = *unit->service ? has_line(text, "WorkingDirectory=", timer->repository, "") && has_line(text, "Environment=HYDRA_HOME=", timer->home, "")
        : has_line(text, "  <string>", timer->repository, "</string>") && has_line(text, "    <string>", timer->home, "</string>");
    free(text);
    return ours;
}
static bool write_entry(const char *path, void (*entry)(struct hydra_text *text, const struct timer *timer), const struct timer *timer) {
    struct hydra_text text = {0}; char directory[F_PATH], *bytes; bool done;
    entry(&text, timer);
    if (!(bytes = hydra_text_take(&text))) return false;
    done = !f_copy(directory, sizeof(directory), path);
    if (done) { *strrchr(directory, '/') = '\0'; done = !f_mkdirs(directory) && !f_write(path, bytes, strlen(bytes), true); }
    free(bytes);
    return done;
}
static bool removed(const char *path) { return !*path || f_present(path) == F_MISSING || !unlink(path); }

static bool launchctl_out(const struct unit *unit) {
    char target[256], *argv[] = {(char *)"launchctl", (char *)"bootout", target, NULL};
    return !f_format(target, sizeof(target), "gui/%lu/%s", (unsigned long)getuid(), unit->name) && quietly(argv);
}
static bool install_launchd(const struct timer *timer, const struct unit *unit) {
    char domain[64], *argv[] = {(char *)"launchctl", (char *)"bootstrap", domain, (char *)unit->file, NULL};
    if (f_format(domain, sizeof(domain), "gui/%lu", (unsigned long)getuid()) || !write_entry(unit->file, timer_launchd, timer)) return false;
    (void)launchctl_out(unit);
    /* An entry that was just unloaded can take a moment to go. */
    for (int left = 5; left > 0; left--) {
        if (quietly(argv)) return true;
        if (left > 1) f_pause(1000);
    }
    (void)unlink(unit->file);
    return false;
}
static bool install_systemd(const struct timer *timer, const struct unit *unit) {
    if (write_entry(unit->file, timer_systemd, timer) && write_entry(unit->service, timer_systemd_service, timer) &&
        systemctl("daemon-reload", NULL, NULL) && systemctl("enable", NULL, unit->name) && systemctl("restart", NULL, unit->name)) return true;
    (void)systemctl("disable", "--now", unit->name);
    (void)unlink(unit->file); (void)unlink(unit->service);
    return false;
}

/* The user's crontab, to free; NULL when it cannot be read, so that nobody's
 * entries are replaced by nothing. */
static char *crontab_read(void) {
    char *argv[] = {(char *)"env", (char *)"LC_ALL=C", (char *)"crontab", (char *)"-l", NULL}, *text = NULL; struct f_capture cap = {0};
    if (!f_run(argv, NULL, 0, SECONDS, &cap)) {
        if (!cap.status) { text = cap.out; cap.out = NULL; }
        else if (cap.err && (strstr(cap.err, "no crontab") || strstr(cap.err, "No crontab"))) text = calloc(1, 1);
    }
    f_capture_free(&cap);
    return text;
}
/* A line that Hydra wrote for this schedule, whatever its times were. */
static bool our_line(const char *line, const struct timer *timer) {
    char start[F_PATH + 16], home[F_PATH + 16], end[F_RECORD_NAME + 32]; size_t length = strlen(line), tail;
    if (f_format(start, sizeof(start), "cd '%s' && ", timer->repository) || f_format(home, sizeof(home), "HYDRA_HOME='%s' ", timer->home) || f_format(end, sizeof(end), " schedule run-now '%s'", timer->name)) return false;
    tail = strlen(end);
    return strstr(line, start) && strstr(line, home) && length >= tail && !strcmp(line + length - tail, end);
}
/* Copies the lines that are not this schedule's. Its title goes with the entry
 * below it, and stays when that is somebody else's. */
static void other_lines(struct hydra_text *text, char *crontab, const struct timer *timer) {
    char title[F_RECORD_NAME + 32]; const char *held = NULL; char *next;
    if (f_format(title, sizeof(title), "# hydra schedule %s:", timer->name)) { text->failed = true; return; }
    for (char *line = crontab; *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = '\0';
        if (our_line(line, timer)) { held = NULL; continue; }
        if (held) hydra_text_format(text, "%s\n", held);
        held = strncmp(line, title, strlen(title)) ? NULL : line;
        if (!held) hydra_text_format(text, "%s\n", line);
    }
    if (held) hydra_text_format(text, "%s\n", held);
}
static bool crontab_write(const char *text) {
    char *argv[] = {(char *)"crontab", (char *)"-", NULL}; struct f_capture cap = {0};
    bool done = !f_run(argv, text, strlen(text), SECONDS, &cap) && !cap.status;
    f_capture_free(&cap);
    return done;
}
static bool crontab_change(const struct timer *timer, bool add) {
    char *crontab = crontab_read(), *changed; struct hydra_text text = {0}; bool done;
    if (!crontab) return false;
    other_lines(&text, crontab, timer);
    if (add) timer_crontab(&text, timer);
    free(crontab);
    changed = hydra_text_take(&text);
    done = changed && crontab_write(changed);
    free(changed);
    return done;
}
/* One lock for the user, because every project and every HYDRA_HOME shares the
 * crontab. */
static bool crontab_locked(const struct timer *timer, bool add) {
    const char *home = getenv("HOME"); char locks[F_PATH], lock[F_PATH]; bool done;
    if (!home || f_path(locks, sizeof(locks), home, ".hydra/locks") || f_mkdirs(locks) || f_path(lock, sizeof(lock), locks, "crontab.lock")) return false;
    if (!f_lock_at(lock, "change the crontab", 200)) return false;
    done = crontab_change(timer, add);
    f_unlock_at(lock);
    return done;
}

static bool install_loaded(const struct schedule *schedule, const struct timer *timer, const char *format) {
    struct unit unit; char recovery[192]; bool cron = !strcmp(format, "crontab"), done;
    if (!cron && (!unit_of(timer, format, &unit) || !owned(timer, &unit)))
        return f_say_no(&schedule->by, "timer_failed", "add this schedule under another name", "another project already installed a timer for a schedule named '%s'", timer->name);
    done = cron ? crontab_locked(timer, true) : *unit.service ? install_systemd(timer, &unit) : install_launchd(timer, &unit);
    if (done) return true;
    if (!cron && !f_record_put(schedule->directory, "timer-installed", "")) return f_say_failed(&schedule->by);
    return !f_format(recovery, sizeof(recovery), "install the entry yourself: hydra schedule status %s --format %s", timer->name, format) &&
        f_say_no(&schedule->by, "timer_failed", recovery, "the %s timer could not be installed; no timer was added", format);
}
bool timer_install(const struct schedule *schedule, const char *format) {
    struct timer timer; char old[16]; bool done;
    f_record_copy(schedule->directory, "timer-installed", old, sizeof(old));
    if (*old && strcmp(old, format) && !timer_uninstall(schedule)) return false;
    if (!timer_keep_path(schedule)) return f_say_failed(&schedule->by);
    done = timer_load(schedule, &timer) && install_loaded(schedule, &timer, format);
    timer_free(&timer);
    if (!done) return false;
    return f_record_put(schedule->directory, "timer-installed", format) && schedule_event(schedule, "schedule.timer-installed", "format=%s", format) ? true : f_say_failed(&schedule->by);
}

/* An entry that somebody else has put in its place since stays. */
static bool remove_entry(const struct schedule *schedule, const struct timer *timer, const char *format) {
    struct unit unit;
    if (!strcmp(format, "crontab"))
        return crontab_locked(timer, false) || f_say_no(&schedule->by, "timer_failed", "remove the entry with crontab -e", "the crontab could not be changed");
    if (!unit_of(timer, format, &unit)) return f_say_failed(&schedule->by);
    if (!owned(timer, &unit)) return true;
    if (*unit.service) (void)systemctl("disable", "--now", unit.name); else (void)launchctl_out(&unit);
    if (!removed(unit.file) || !removed(unit.service)) return f_say_failed(&schedule->by);
    if (*unit.service) (void)systemctl("daemon-reload", NULL, NULL);
    return true;
}
bool timer_uninstall(const struct schedule *schedule) {
    struct timer timer; char format[16]; bool done;
    f_record_copy(schedule->directory, "timer-installed", format, sizeof(format));
    if (!*format) return true;
    done = timer_load(schedule, &timer) && remove_entry(schedule, &timer, format);
    timer_free(&timer);
    if (!done) return false;
    return f_record_put(schedule->directory, "timer-installed", "") && schedule_event(schedule, "schedule.timer-removed", "format=%s", format) ? true : f_say_failed(&schedule->by);
}
