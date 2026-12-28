#define _XOPEN_SOURCE 700
#include "fleet/head/start.h"
#include "fleet/events/events.h"
#include "fleet/head/head.h"
#include "fleet/reports/reports.h"
#include "fleet/state/locks.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/state/stage.h"
#include "fleet/state/trust.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

bool start_place_records(struct start *start) {
    return !f_format(start->head.directory, sizeof(start->head.directory), "%s/projects/%s/heads/%s", f_state_root(), start->head.project, start->head.id) &&
        !f_format(start->record, sizeof(start->record), "%s/instances/%s", start->head.directory, start->instance);
}
static bool lock_state(const struct start *start, const char *operation, char lock[96]) { return !f_format(lock, 96, "state_%s", start->head.project) && f_lock(lock, operation); }

static const char *known(const char *value) { return *value ? value : "unavailable"; }
/* The instance, with the programs it is started with. */
static void put_instance(struct f_stage *stage, const struct start *start, time_t now) {
    const struct profile *profile = &start->profile;
    f_stage_put(stage, "instance-id", start->instance); f_stage_put(stage, "session", start->session);
    f_stage_put(stage, "terminal-mode", start->headless ? "headless" : "interactive"); f_stage_put_time(stage, "started-at", now);
    f_stage_put(stage, "provider-session-id", start->conversation); f_stage_put(stage, "admission-id", start->place.id);
    f_stage_put(stage, "resolved-profile", profile->name); f_stage_put(stage, "profile-executable", profile->agent ? profile->command : "none");
    f_stage_put(stage, "profile-version", profile->own ? "user-declared" : known(profile->version)); f_stage_put(stage, "hydra-version", F_VERSION);
}

/* --- a new head --- */

static void put_answer(struct f_stage *stage, const char *name, char *answer) { f_stage_put(stage, name, answer ? answer : ""); free(answer); }
/* What it was made with (hydra provenance). */
static void put_provenance(struct f_stage *stage, const struct start *start, const struct head_new *new) {
    static const char *const git_version[] = {"--version", NULL}; char digest[F_CONFIG_DIGEST], task[72], checkout[F_PATH]; bool config;
    put_answer(stage, "provenance/git-version", git_answer(NULL, git_version));
    put_answer(stage, "provenance/tmux-version", start->headless ? strdup("unavailable") : terminal_ask((const char *const[]){"-V", NULL}));
    f_stage_put(stage, "provenance/hydra-version", F_VERSION); f_stage_put(stage, "provenance/base-ref", new->base);
    if (stage->failed || !f_record_digest(stage->path, "task", task)) { stage->failed = true; return; }
    f_stage_put(stage, "provenance/task-hash", task); f_stage_put_time(stage, "provenance/task-bytes", (time_t)strlen(new->task));
    config = f_project_checkout(checkout) && f_project_digest(checkout, digest);
    f_stage_put(stage, "provenance/trusted-config-hash", config ? digest : "unavailable"); f_stage_put(stage, "provenance/lifecycle-sources", "hydra,generic-ingest");
}
static void put_head(struct f_stage *stage, const struct start *start, const struct head_new *new, time_t now) {
    const struct { const char *name, *value; } rows[] = {
        {"head-id", start->head.id}, {"branch", start->branch}, {"session", start->session}, {"terminal-mode", start->headless ? "headless" : "interactive"},
        {"profile", start->profile.name}, {"group", *new->group ? new->group : "-"}, {"dependencies", *new->after ? new->after : "-"},
        {"pr", *new->pull_request ? new->pull_request : "-"}, {"current-instance", start->instance}, {"desired-state", start->headless ? "headless" : "running"},
        {"completion-policy", *new->policy ? new->policy : "declared-done"}, {"worktree", start->tree}, {"base-ref", new->base}};
    for (size_t i = 0; i < sizeof(rows) / sizeof(*rows); i++) f_stage_put(stage, rows[i].name, rows[i].value);
    f_stage_put_time(stage, "created-at", now);
    f_stage_put_text(stage, "task", new->task, ""); f_stage_put_text(stage, "scopes", new->scopes, ""); f_stage_put_text(stage, "events/events.jsonl", "", "");
}
static bool make_directories(struct f_stage *stage, const struct start *start) {
    char instance[F_PATH];
    return !stage->failed && !f_path(instance, sizeof(instance), "instances", start->instance) && f_record_make(stage->path, instance) && f_record_make(stage->path, "events/archive") && f_record_make(stage->path, "provenance");
}
static bool make_head(const struct start *start, const struct head_new *new, const char *heads) {
    struct f_stage stage = f_stage_open(heads, "head"), instance = {.failed = true}; time_t now = time(NULL);
    if (!make_directories(&stage, start)) stage.failed = true;
    put_head(&stage, start, new, now); put_provenance(&stage, start, new);
    instance.failed = f_format(instance.path, sizeof(instance.path), "%s/instances/%s", stage.path, start->instance) != 0;
    put_instance(&instance, start, now);
    f_stage_put(&instance, "observed-status", "starting"); f_stage_put(&instance, "observed-source", "hydra"); f_stage_put(&instance, "observed-confidence", "exact");
    f_stage_put_time(&instance, "observed-at", now); f_stage_put(&instance, "observed-exit-code", "");
    if (instance.failed) stage.failed = true;
    return f_stage_publish(&stage, start->head.directory);
}
bool record_head(const struct start *start, const struct head_new *new) {
    char lock[96], heads[F_PATH]; struct f_head other; bool made;
    if (f_format(heads, sizeof(heads), "%s/projects/%s/heads", f_state_root(), start->head.project) || !lock_state(start, "state head create", lock)) return false;
    /* Another command may have made one meanwhile. */
    made = !f_head_of_branch(start->branch, &other) && make_head(start, new, heads);
    f_unlock(lock);
    return made;
}

/* --- a new instance of an old one --- */

static char *value_or_none(const char *directory, const char *name) { return f_record_file(directory, name) ? f_record_text(directory, name) : NULL; }
static bool put_back(const char *directory, const char *name, const char *value) {
    char path[F_PATH];
    if (value) return f_record_put(directory, name, value);
    return !f_path(path, sizeof(path), directory, name) && (!unlink(path) || f_present(path) == F_MISSING);
}
void record_before_free(struct record_before *before) {
    free(before->session); free(before->state); free(before->superseded); free(before->ended);
    *before = (struct record_before){0};
}
static bool previous_record(const struct start *start, const struct record_before *before, char path[F_PATH]) { return !f_format(path, F_PATH, "%s/instances/%s", start->head.directory, before->instance); }
/* The current instance is named last, so a stop on the way leaves the old one. */
static bool take_over(const struct start *start, const char *previous) {
    const char *head = start->head.directory;
    return f_record_put(previous, "superseded-by", start->instance) && f_record_put_number(previous, "ended-at", (int64_t)time(NULL)) &&
        f_record_put(head, "session", start->session) && f_record_put(head, "desired-state", start->headless ? "headless" : "running") && f_record_put(head, "current-instance", start->instance);
}
static bool give_over(const struct start *start, const struct record_before *before, const char *previous) {
    const char *head = start->head.directory;
    return put_back(head, "session", before->session) && put_back(head, "desired-state", before->state) && put_back(previous, "superseded-by", before->superseded) &&
        put_back(previous, "ended-at", before->ended) && put_back(head, "current-instance", before->instance) && !f_remove_tree(start->record);
}
static bool make_instance(const struct start *start, const char *recipe, struct record_before *before) {
    char instances[F_PATH], previous[F_PATH]; struct f_stage stage;
    f_record_copy(start->head.directory, "current-instance", before->instance, sizeof(before->instance));
    if (!f_valid_id(before->instance, "instance_") || !previous_record(start, before, previous)) return false;
    before->session = value_or_none(start->head.directory, "session"); before->state = value_or_none(start->head.directory, "desired-state");
    before->superseded = value_or_none(previous, "superseded-by"); before->ended = value_or_none(previous, "ended-at");
    if (f_path(instances, sizeof(instances), start->head.directory, "instances")) return false;
    stage = f_stage_open(instances, "instance");
    put_instance(&stage, start, time(NULL)); f_stage_put(&stage, "resume-recipe", recipe);
    if (!f_stage_publish(&stage, start->record)) return false;
    if (take_over(start, previous)) return true;
    (void)give_over(start, before, previous);
    return false;
}
bool record_instance(const struct start *start, const char *recipe, struct record_before *before) {
    char lock[96]; bool made;
    *before = (struct record_before){0};
    if (!lock_state(start, "create lifecycle instance", lock)) return false;
    made = make_instance(start, recipe, before);
    f_unlock(lock);
    return made;
}
bool record_undo(const struct start *start, const struct record_before *before) {
    char lock[96], previous[F_PATH]; bool undone;
    if (!previous_record(start, before, previous) || !lock_state(start, "abort lifecycle instance", lock)) return false;
    undone = f_record_is(start->head.directory, "current-instance", start->instance) && give_over(start, before, previous);
    f_unlock(lock);
    return undone;
}

/* --- events --- */

bool record_event(const struct start *start, const char *type, const char *payload) {
    struct event_stream stream;
    return event_stream_of(&stream, start->head.project, start->head.id) && event_record(&stream, &(struct event_new){start->instance, type, "hydra", "local", payload, ""}, NULL);
}
