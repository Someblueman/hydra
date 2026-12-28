#define _XOPEN_SOURCE 700
#include "fleet/head/spawn.h"
#include "fleet/state/lifecycle.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>

#define PATIENCE_MS (60L * 60L * 1000L)
#define PAUSE_MS 1000

/* One of the list: a branch and what has to hold of its head. */
struct wanted { char branch[512]; const char *condition; };
static bool read_one(const char *entry, struct wanted *wanted) {
    char *colon;
    if (f_copy(wanted->branch, sizeof(wanted->branch), entry)) return false;
    if ((colon = strchr(wanted->branch, ':'))) *colon = '\0';
    wanted->condition = colon ? colon + 1 : "complete";
    return true;
}
static void split(struct words *entries, const char *list) {
    for (size_t length; ; list += length + 1) {
        length = strcspn(list, ","); words_add(entries, list, length);
        if (!list[length]) return;
    }
}

/* --- is it one? --- */

static bool wrong(const char *what, const char *value, const char *end) { fprintf(stderr, "Error: %s%s%s\n", what, value, end); return false; }
static bool one_valid(const char *entry) {
    static const char *const conditions[] = {"complete", "outcome=done", "outcome=failed", "outcome=blocked", "outcome=terminal", "observed=exited", "observed=failed", "liveness=stopped", NULL};
    struct wanted wanted; struct f_head head;
    if (!*entry) return wrong("Empty dependency in specification", "", "");
    if (!read_one(entry, &wanted)) return wrong("Dependency is too long: ", entry, "");
    if (!f_listed(conditions, wanted.condition)) return wrong("Unsupported dependency evidence '", wanted.condition, "'");
    if (!f_head_of_branch(wanted.branch, &head)) fprintf(stderr, "Warning: Dependency '%s' has no durable head state\n", wanted.branch);
    return true;
}
static bool seen(const struct words *branches, const char *branch) {
    for (size_t i = 0; i < branches->count; i++) if (!strcmp(branches->at[i], branch)) return true;
    return false;
}
/* Adds the branches in list that are not there yet. */
static void add_branches(struct words *branches, const char *list) {
    struct words entries = {0}; struct wanted wanted;
    split(&entries, list);
    for (size_t i = 0; i < entries.count; i++)
        if (read_one(entries.at[i], &wanted) && *wanted.branch && strcmp(wanted.branch, "-") && !seen(branches, wanted.branch)) words_add(branches, wanted.branch, strlen(wanted.branch));
    words_free(&entries);
}
/* Whether the branch is among all that its own dependencies wait for. */
static bool waits_for_itself(const char *branch, const char *after) {
    struct words branches = {0}; struct f_head head; bool itself;
    add_branches(&branches, after);
    for (size_t i = 0; i < branches.count; i++) {
        char *next = f_head_of_branch(branches.at[i], &head) ? f_head_field(&head, "dependencies") : NULL;
        if (next && *next) add_branches(&branches, next);
        free(next);
    }
    itself = seen(&branches, branch);
    words_free(&branches);
    return itself;
}
bool after_valid(const char *branch, const char *after) {
    struct words entries = {0}; bool valid = true;
    if (after[strspn(after, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_/,.=:-")]) return wrong("Invalid characters in dependency specification", "", "");
    split(&entries, after);
    for (size_t i = 0; valid && i < entries.count; i++) valid = one_valid(entries.at[i]);
    words_free(&entries);
    return valid && (!waits_for_itself(branch, after) || wrong("Circular dependency detected: '", branch, "' would wait for itself"));
}

/* --- waiting --- */

/* A session that is gone is no evidence of anything done. */
static bool holds(const char *entry) {
    struct wanted wanted; struct f_head head; struct f_lifecycle state; struct f_sessions sessions; bool met;
    if (!read_one(entry, &wanted) || !f_head_of_branch(wanted.branch, &head)) return false;
    f_sessions_load(&sessions, head.project);
    met = f_lifecycle_load(&state, &head, &sessions) && *state.instance && f_lifecycle_meets(&state, wanted.condition);
    f_lifecycle_free(&state); f_sessions_free(&sessions);
    return met;
}
static bool all_hold(const struct words *entries, long waited) {
    struct hydra_text pending = {0}; char *text; bool all;
    for (size_t i = 0; i < entries->count; i++) if (!holds(entries->at[i])) hydra_text_format(&pending, "%s%s", pending.length ? ", " : "", entries->at[i]);
    text = hydra_text_take(&pending);
    all = text && !*text;
    if (text && *text) fprintf(stderr, "\rWaiting for: %s (%lds elapsed)...", text, waited / 1000);
    free(text);
    return all;
}
bool after_wait(const char *after) {
    struct words entries = {0}; long began = f_milliseconds(), waited = 0; bool done;
    if (!*after) return true;
    fprintf(stderr, "Waiting for dependencies: %s\n", after);
    split(&entries, after);
    while (!(done = all_hold(&entries, waited)) && waited < PATIENCE_MS) { f_pause(PAUSE_MS); waited = f_milliseconds() - began; }
    words_free(&entries);
    if (done) fputs("Dependencies complete, proceeding with spawn\n", stderr);
    else fprintf(stderr, "\nError: Timeout waiting for dependencies after %lds\nError: Dependency wait failed or timed out\n", waited / 1000);
    return done;
}
