#include "fleet/terminal/terminal.h"
#include "fleet/support/caller.h"
#include "fleet/support/process.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* hydra wait-idle: until no terminal has changed for a while. */

#define LOOK_EVERY 2000L

struct quiet { const char *session; char *text; long since; };

static void look(struct quiet *q, long now) {
    char *text = session_text(q->session, 0);
    if (text && q->text && !strcmp(text, q->text)) { free(text); return; }
    if (!text && !q->text) return;
    free(q->text); q->text = text; q->since = now;
}
/* A session that ended is idle, and so is a head without a terminal: its
 * lifecycle says whether its agent works. */
static bool all_quiet(struct quiet *all, size_t count, const char *project, long seconds) {
    struct f_sessions sessions = {0}; bool quiet = true; long now = f_milliseconds();
    if (count) f_sessions_load(&sessions, project);
    for (size_t i = 0; i < count; i++) {
        if (!f_sessions_has(&sessions, all[i].session)) continue;
        look(&all[i], now);
        if (now - all[i].since < seconds * 1000) quiet = false;
    }
    f_sessions_free(&sessions);
    return quiet;
}
static int wait_for(const struct list_heads *list, struct quiet *all, long seconds, long timeout) {
    long start = f_milliseconds(), elapsed; size_t count = 0;
    for (size_t i = 0; i < list->count; i++) if (row_open(&list->rows[i])) { all[count] = (struct quiet){.session = list->rows[i].session, .since = start}; look(&all[count++], start); }
    while ((elapsed = (f_milliseconds() - start) / 1000) < timeout) {
        if (all_quiet(all, count, list->heads.project, seconds)) { printf("\nAll sessions idle for %lds\n", seconds); return 0; }
        printf("\r[%lds] Waiting...  ", elapsed); (void)fflush(stdout);
        f_pause(LOOK_EVERY);
    }
    printf("Timeout after %lds\n", timeout);
    return 1;
}
int wait_idle_command(int argc, char **argv) {
    const char *group = ""; int64_t seconds = 10, timeout = 300; struct list_heads list; struct quiet *all; int status = 1;
    const struct f_option options[] = {{.name = "-s", .number = &seconds, .most = 1000000}, {.name = "--seconds", .number = &seconds, .most = 1000000}, {.name = "-t", .number = &timeout, .most = 100000000},
        {.name = "--timeout", .number = &timeout, .most = 100000000}, {.name = "-g", .text = &group}, {.name = "--group", .text = &group}, {.name = NULL}};
    if (!f_options(&(struct f_caller){.command = "wait-idle"}, options, argc, argv) || !rows_load(&list, *group ? group : NULL)) return 1;
    if (!list.count) {
        if (*group) printf("No sessions found in group '%s'\n", group); else puts("No active sessions");
        list_free(&list);
        return *group != '\0';
    }
    if (*group) printf("Waiting for group '%s' to become idle...\n", group); else puts("Waiting for all sessions to become idle...");
    printf("Idle threshold: %llds, timeout: %llds\n", (long long)seconds, (long long)timeout);
    if ((all = calloc(list.count, sizeof(*all)))) status = wait_for(&list, all, (long)seconds, (long)timeout);
    for (size_t i = 0; all && i < list.count; i++) free(all[i].text);
    free(all); list_free(&list);
    return status;
}
