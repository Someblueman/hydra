#include "fleet/schedule/schedule.h"
#include "fleet/support/files.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

/* Exact entries for the timers of this computer. Every one runs the same
 * public command from the repository, with HYDRA_HOME and the PATH that was
 * kept when the schedule was made. */
const char *const timer_formats[] = {"crontab", "systemd", "launchd", "all", "default", NULL};

bool cadence_read(const char *text, struct cadence *cadence) {
    size_t digits = strspn(text, "0123456789"); int64_t count;
    if (*text < '1' || *text > '9' || digits > 4 || !text[digits] || text[digits + 1]) return false;
    count = strtoll(text, NULL, 10);
    *cadence = (struct cadence){.count = count, .unit = text[digits]};
    switch (cadence->unit) {
    case 'm': cadence->seconds = count * 60; return count < 60 && 60 % count == 0;
    case 'h': cadence->seconds = count * 3600; return count < 24 && 24 % count == 0;
    case 'd': cadence->seconds = count * 86400; return count <= 28;
    default: return false;
    }
}

/* Paths go as they are into three languages that quote differently, so a
 * character that one of them would read otherwise is refused. */
static bool plain(const char *path) { return *path && !strpbrk(path, "'\"\\%<>&$` \t\n"); }
/* The absolute directories of PATH that an entry can quote, each once. A
 * timer starts with a bare PATH, where tmux, gh or an agent is often missing. */
bool timer_keep_path(const struct schedule *schedule) {
    const char *own = getenv("PATH"); struct hydra_text kept = {0}; char *list = strdup(own ? own : ""), *line, *part, *next; bool done;
    if (!list) return false;
    hydra_text_add(&kept, ":");
    for (part = list; part; part = next) {
        char entry[F_PATH + 2];
        if ((next = strchr(part, ':'))) *next++ = '\0';
        if (*part != '/' || !plain(part) || f_format(entry, sizeof(entry), ":%s:", part) || kept.failed || strstr(kept.bytes, entry)) continue;
        hydra_text_add(&kept, part); hydra_text_add(&kept, ":");
    }
    free(list);
    if (!(line = hydra_text_take(&kept))) return false;
    line[strlen(line) - 1] = '\0';
    done = f_record_put(schedule->directory, "path", *line ? line + 1 : "");
    free(line);
    return done;
}
void timer_free(struct timer *timer) { free(timer->every); free(timer->path); timer->every = timer->path = NULL; }
bool timer_load(const struct schedule *schedule, struct timer *timer) {
    const char *paths[3];
    *timer = (struct timer){.home = f_home, .binary = f_hydra, .every = f_record_text(schedule->directory, "every"), .path = f_record_text(schedule->directory, "path"),
        .reboot = f_record_is(schedule->directory, "reboot-recovery", "true")};
    if (!timer->every || !timer->path || f_copy(timer->name, sizeof(timer->name), schedule->name) || f_copy(timer->repository, F_PATH, schedule->by.repository) || !cadence_read(timer->every, &timer->cadence))
        return f_say_failed(&schedule->by);
    paths[0] = timer->repository; paths[1] = timer->home; paths[2] = timer->binary;
    for (size_t i = 0; i < 3; i++)
        if (!plain(paths[i])) return f_say_no(&schedule->by, "unsupported_path", "move the repository, HYDRA_HOME or the hydra binary to a plain path", "path contains characters timer entries cannot quote safely: %s", paths[i]);
    return true;
}

/* A cadence of several days gets a daily entry: cron and systemd count days
 * from the start of each month, and run-now skips a slot that has fired. */
static void cron_fields(struct hydra_text *text, const struct cadence *cadence) {
    if (cadence->unit == 'm') hydra_text_format(text, "*/%" PRId64 " * * * *", cadence->count);
    else if (cadence->unit == 'd') hydra_text_add(text, "0 0 * * *");
    else if (cadence->count == 1) hydra_text_add(text, "0 * * * *");
    else hydra_text_format(text, "0 */%" PRId64 " * * *", cadence->count);
}
static void on_calendar(struct hydra_text *text, const struct cadence *cadence) {
    if (cadence->unit == 'm') hydra_text_format(text, "*-*-* *:0/%" PRId64 ":00", cadence->count);
    else if (cadence->unit == 'd') hydra_text_add(text, "*-*-* 00:00:00");
    else hydra_text_format(text, "*-*-* 0/%" PRId64 ":00:00", cadence->count);
}
static void shell_command(struct hydra_text *text, const struct timer *timer) {
    hydra_text_format(text, " cd '%s' && ", timer->repository);
    if (*timer->path) hydra_text_format(text, "PATH='%s' ", timer->path);
    hydra_text_format(text, "HYDRA_HOME='%s' HYDRA_NONINTERACTIVE=1 '%s' schedule run-now '%s'\n", timer->home, timer->binary, timer->name);
}
void timer_crontab(struct hydra_text *text, const struct timer *timer) {
    hydra_text_format(text, "# hydra schedule %s: every %s\n", timer->name, timer->every);
    cron_fields(text, &timer->cadence); shell_command(text, timer);
    if (timer->reboot) { hydra_text_add(text, "@reboot"); shell_command(text, timer); }
}
void timer_systemd(struct hydra_text *text, const struct timer *timer) {
    hydra_text_format(text, "[Unit]\nDescription=Hydra schedule %s (every %s)\n\n[Timer]\nOnCalendar=", timer->name, timer->every);
    on_calendar(text, &timer->cadence);
    hydra_text_format(text, "\nPersistent=%s\nUnit=hydra-schedule-%s.service\n\n[Install]\nWantedBy=timers.target\n", timer->reboot ? "true" : "false", timer->name);
}
/* KillMode=process: a tmux server that a firing starts outlives it. */
void timer_systemd_service(struct hydra_text *text, const struct timer *timer) {
    hydra_text_format(text, "[Unit]\nDescription=Hydra schedule %s firing\n\n[Service]\nType=oneshot\nKillMode=process\nWorkingDirectory=%s\n", timer->name, timer->repository);
    if (*timer->path) hydra_text_format(text, "Environment=PATH=%s\n", timer->path);
    hydra_text_format(text, "Environment=HYDRA_HOME=%s\nEnvironment=HYDRA_NONINTERACTIVE=1\nExecStart=%s schedule run-now %s\n", timer->home, timer->binary, timer->name);
}
/* AbandonProcessGroup: the same for launchd. */
void timer_launchd(struct hydra_text *text, const struct timer *timer) {
    hydra_text_format(text, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!-- ~/Library/LaunchAgents/com.hydra.schedule.%s.plist -->\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n<plist version=\"1.0\">\n<dict>\n", timer->name);
    hydra_text_format(text, "  <key>Label</key>\n  <string>com.hydra.schedule.%s</string>\n  <key>ProgramArguments</key>\n  <array>\n    <string>%s</string>\n"
        "    <string>schedule</string>\n    <string>run-now</string>\n    <string>%s</string>\n  </array>\n", timer->name, timer->binary, timer->name);
    hydra_text_format(text, "  <key>WorkingDirectory</key>\n  <string>%s</string>\n  <key>EnvironmentVariables</key>\n  <dict>\n", timer->repository);
    if (*timer->path) hydra_text_format(text, "    <key>PATH</key>\n    <string>%s</string>\n", timer->path);
    hydra_text_format(text, "    <key>HYDRA_HOME</key>\n    <string>%s</string>\n    <key>HYDRA_NONINTERACTIVE</key>\n    <string>1</string>\n  </dict>\n", timer->home);
    hydra_text_format(text, "  <key>StartInterval</key>\n  <integer>%" PRId64 "</integer>\n  <key>RunAtLoad</key>\n  <%s/>\n  <key>AbandonProcessGroup</key>\n  <true/>\n</dict>\n</plist>\n",
        timer->cadence.seconds, timer->reboot ? "true" : "false");
}

static void shown_crontab(struct hydra_text *text, const struct timer *timer) {
    struct hydra_text entry = {0}; char *lines; size_t title;
    timer_crontab(&entry, timer);
    if (!(lines = hydra_text_take(&entry))) { text->failed = true; return; }
    title = strcspn(lines, "\n");
    lines[title] = '\0';
    hydra_text_format(text, "%s (install with crontab -e)\n%s", lines, lines + title + 1);
    free(lines);
}
static void shown_systemd(struct hydra_text *text, const struct timer *timer) {
    hydra_text_format(text, "# ~/.config/systemd/user/hydra-schedule-%s.timer\n", timer->name); timer_systemd(text, timer);
    hydra_text_format(text, "\n# ~/.config/systemd/user/hydra-schedule-%s.service\n", timer->name); timer_systemd_service(text, timer);
}
char *timer_text(const struct timer *timer, const char *format) {
    static const struct { const char *format; void (*write)(struct hydra_text *text, const struct timer *timer); } kinds[] = {
        {"crontab", shown_crontab}, {"systemd", shown_systemd}, {"launchd", timer_launchd}};
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        struct hydra_text text = {0};
        if (strcmp(kinds[i].format, format)) continue;
        kinds[i].write(&text, timer);
        return hydra_text_take(&text);
    }
    return NULL;
}
