#define _XOPEN_SOURCE 700
#include "fleet/waiting/waiting.h"
#include "fleet/phone/phone.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct follower { struct instance instance; const char *profile; };

/* What a row does to the record; false when it says nothing known. event is what
 * to tell, or NULL. */
static bool apply(const struct follower *follower, const struct status_row *row, const char **event) {
    char key[96], detail[164]; bool changed, blocked = !strcmp(row->state, "blocked"), done = !strcmp(row->state, "done"), named = strcmp(row->id, "-") != 0;
    struct over over = {.key = key, .turn = strcmp(row->state, "clear") || !named}; struct waiting wait = {.kind = row->kind, .key = key, .detail = detail};
    if (blocked && strcmp(row->kind, "permission") && strcmp(row->kind, "question")) return false;
    if (f_format(key, sizeof(key), "status/%s", row->id)) return false;
    waiting_detail(detail, row->detail);
    if (blocked) *event = "lifecycle.waiting";
    if (!blocked && !done && strcmp(row->state, "idle")) return (!strcmp(row->state, "working") || !strcmp(row->state, "clear")) && record_change(&follower->instance, &over, NULL);
    if (!blocked) wait = (struct waiting){.kind = "turn", .key = "status/turn", .detail = "-"};
    if (done) *event = "lifecycle.turn-ended";
    changed = record_change(&follower->instance, &over, &wait);
    if (changed && *event) phone_wait(&follower->instance, &wait);
    return changed;
}
static void tell(const struct follower *follower, const struct status_row *row, const char *event) {
    char payload[64] = "{}";
    if (!strcmp(event, "lifecycle.waiting") && f_format(payload, sizeof(payload), "{\"kind\":\"%s\",\"tool\":null}", row->kind)) return;
    instance_event(&follower->instance, event, follower->profile, payload);
}
/* Ends once the instance is no longer the head's current one with its agent
 * running. */
static bool follow(void *context, const struct status_row *row) {
    const struct follower *follower = context; const char *event = NULL;
    if (!instance_current(&follower->instance)) return false;
    if (!*row->id || row->id[strspn(row->id, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_./-")]) return true;
    if (!instance_lock(&follower->instance, "record agent wait")) return !f_stopped;
    if (!apply(follower, row, &event)) event = NULL;
    instance_unlock(&follower->instance);
    if (!strcmp(row->state, "done") || !strcmp(row->state, "idle")) usage_record(&follower->instance, follower->profile, NULL);
    if (event) tell(follower, row, event);
    return !f_stopped;
}
/* The end of the lines is the end of the agent, so nothing waits after it. */
static int ended(const struct follower *follower) {
    char path[F_PATH];
    if (f_present(follower->instance.directory) != F_FOUND || f_path(path, sizeof(path), follower->instance.directory, "waiting")) return 0;
    if (!instance_lock(&follower->instance, "record agent wait")) return 1;
    (void)unlink(path);
    instance_unlock(&follower->instance);
    return 0;
}
static bool follower_of(struct follower *follower, const char *command, int argc, char **argv) {
    *follower = (struct follower){.profile = argc ? argv[0] : ""};
    if (argc == 4 && *argv[0] && !argv[0][strspn(argv[0], "abcdefghijklmnopqrstuvwxyz0123456789_-")] && instance_of(&follower->instance, argv[1], argv[2], argv[3])) return true;
    fprintf(stderr, "Usage: hydra adapter %s <profile> <project-id> <head-id> <instance-id>\n", command);
    return false;
}
int agent_output_command(int argc, char **argv) {
    struct follower follower;
    if (!follower_of(&follower, "agent-output", argc, argv)) return 1;
    output_read(STDIN_FILENO, !strcmp(follower.profile, "gemini"), follow, &follower);
    return ended(&follower);
}
int agent_status_command(int argc, char **argv) {
    struct follower follower; char *line = NULL; size_t room = 0; bool on = true;
    if (!follower_of(&follower, "agent-status", argc, argv)) return 1;
    while (on && getline(&line, &room, stdin) > 0) {
        char *part[4] = {line, NULL, NULL, NULL};
        line[strcspn(line, "\n")] = '\0';
        for (size_t i = 1; i < 4 && (part[i] = strchr(part[i - 1], '\t')); i++) *part[i]++ = '\0';
        if (part[3]) on = follow(&follower, &(struct status_row){part[0], part[1], part[2], part[3]});
    }
    free(line);
    return ended(&follower);
}
