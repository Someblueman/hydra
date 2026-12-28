#include "fleet/terminal/terminal.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* hydra group: a name that heads share. hydra group status is in
 * fleet/list/group_cli.c. */

#define USAGE "run hydra group --help"

static const struct f_caller by = {.command = "group"};

/* "-" stands for no group. */
static bool name_valid(const char *name) {
    if (*name && *name != '-' && strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == strlen(name)) return true;
    return f_say_no(&by, "invalid_input", USAGE, "Invalid group name '%s' (use alphanumeric, dash, underscore)", name);
}
/* "-" clears it. */
static bool put_group(const char *branch, const char *name) {
    struct f_head head; char lock[96]; bool done;
    if (!f_head_of_branch(branch, &head) || f_format(lock, sizeof(lock), "state_%s", head.project) || !f_lock(lock, "head state mutation")) return false;
    done = f_record_is(head.directory, "branch", branch) && f_record_put(head.directory, "group", name);
    f_unlock(lock);
    return done;
}
static bool has_head(const char *branch) { struct f_head head; return f_head_of_branch(branch, &head) && f_record_has(head.directory, "session"); }

static int create(int argc, char **argv) {
    size_t added = 0, skipped = 0; const char *name = argc ? argv[0] : "";
    if (argc < 2) { (void)f_say_no(&by, "invalid_input", "run hydra group create <group-name> <branch> [branch...]", "Group name and at least one branch required"); return 1; }
    if (!name_valid(name)) return 1;
    for (int i = 1; i < argc; i++) {
        if (!has_head(argv[i])) { fprintf(stderr, "Warning: No session found for branch '%s', skipping\n", argv[i]); skipped++; }
        else if (put_group(argv[i], name)) { printf("Added '%s' to group '%s'\n", argv[i], name); added++; }
        else { fprintf(stderr, "Error: Failed to add '%s' to group\n", argv[i]); skipped++; }
    }
    printf("\nGroup '%s': %zu added, %zu skipped\n", name, added, skipped);
    return !added;
}

/* A head without a terminal is at work until its agent was seen to stop. */
static bool working(const struct list_row *row) {
    static const char *const over[] = {"idle", "exited", "failed", "unavailable", NULL};
    return row_has_terminal(row) ? row->active : !f_listed(over, row->state.observed);
}
/* The branches still at work, to free; "" when there are none. */
static char *pending(const char *group, size_t *count) {
    struct list_heads list; struct hydra_text names = {0};
    *count = 0;
    if (!rows_load(&list, group)) return NULL;
    hydra_text_add(&names, "");
    for (size_t i = 0; i < list.count; i++) if (working(&list.rows[i])) hydra_text_format(&names, "%s%s", (*count)++ ? "," : "", list.rows[i].branch);
    list_free(&list);
    return hydra_text_take(&names);
}
static int wait_group(const char *group, long timeout, long poll) {
    long start = f_milliseconds(), elapsed;
    while ((elapsed = (f_milliseconds() - start) / 1000) < timeout) {
        size_t count; char *names = pending(group, &count);
        if (!names) return 1;
        if (!count) printf("\nAll sessions in group '%s' have completed!\n", group);
        else printf("\r[%lds] Waiting for %zu session(s): %s...    ", elapsed, count, names);
        (void)fflush(stdout); free(names);
        if (!count) return 0;
        f_pause(poll * 1000);
    }
    putchar('\n'); (void)fflush(stdout);
    fprintf(stderr, "Error: Timeout after %lds\n", elapsed);
    return 1;
}
static int wait_members(int argc, char **argv) {
    struct f_caller waiting = {.command = "group wait"}; int64_t timeout = 3600, poll = 5; struct list_heads list; size_t count;
    const struct f_option options[] = {{.name = "-t", .number = &timeout, .most = 100000000}, {.name = "--timeout", .number = &timeout, .most = 100000000},
        {.name = "-p", .number = &poll, .least = 1, .most = 86400}, {.name = "--poll", .number = &poll, .least = 1, .most = 86400}, {.name = NULL}};
    f_caller_json(&waiting, &argc, argv);
    if (!f_options_among(&waiting, options, &argc, argv)) return 1;
    if (argc != 1) { (void)f_say_no(&waiting, "invalid_input", "run hydra group wait <group-name> [-t <timeout>] [-p <poll>]", "%s", argc ? "Too many arguments" : "Group name required"); return 1; }
    if (!rows_load(&list, argv[0])) return 1;
    count = list.count; list_free(&list);
    if (!count) { printf("No sessions found in group '%s'\n", argv[0]); return 0; }
    printf("Waiting for %zu session(s) in group '%s' to complete...\nTimeout: %llds, Poll interval: %llds\n", count, argv[0], (long long)timeout, (long long)poll);
    return wait_group(argv[0], (long)timeout, (long)poll);
}

static int show(const char *branch) {
    struct f_head head; char *group = f_head_of_branch(branch, &head) ? f_head_field(&head, "group") : NULL;
    if (group && *group && strcmp(group, "-") != 0) printf("Group for '%s': %s\n", branch, group);
    else printf("No group assigned to '%s'\n", branch);
    free(group);
    return 0;
}
static int change(const char *branch, const char *name) {
    bool clear = !strcmp(name, "--clear");
    if (!clear && !name_valid(name)) return 1;
    if (!put_group(branch, clear ? "-" : name)) { fprintf(stderr, "Error: Failed to %s group\n", clear ? "clear" : "set"); return 1; }
    if (clear) printf("Cleared group for '%s'\n", branch); else printf("Set group for '%s' to '%s'\n", branch, name);
    return 0;
}
int group_command(int argc, char **argv) {
    if (!argc) { (void)f_say_no(&by, "invalid_input", USAGE, "Branch name or subcommand required"); return 1; }
    if (!strcmp(argv[0], "create")) return create(argc - 1, argv + 1);
    if (!strcmp(argv[0], "wait")) return wait_members(argc - 1, argv + 1);
    if (!strcmp(argv[0], "status")) return group_status_command(argc - 1, argv + 1);
    if (!has_head(argv[0])) { (void)f_say_no(&by, "not_found", "run hydra list", "No session found for branch '%s'", argv[0]); return 1; }
    if (argc > 2) { (void)f_say_no(&by, "invalid_input", USAGE, "Unexpected argument '%s'", argv[2]); return 1; }
    return argc == 1 ? show(argv[0]) : change(argv[0], argv[1]);
}
