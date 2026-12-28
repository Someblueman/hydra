#define _XOPEN_SOURCE 700
#include "fleet/epics/epics.h"
#include "fleet/land/merge.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const struct f_option no_options[] = {{.name = NULL}};
/* For actions that take only an optional epic. */
static bool one_epic(struct epic_ref *ref, int argc, char **argv) {
    const struct f_caller by = ref->by; const char *name = "";
    return epic_words(&by, &(struct epic_words){no_options, &name, 1, "name at most one epic"}, argc, argv) && epic_meant(ref, name);
}

/* --- status, list and what the control centre reads --- */

static bool same_file(const struct epic_ref *ref, const char *one, const char *other) {
    char left[F_PATH], right[F_PATH], digests[2][65];
    return !f_path(left, sizeof(left), ref->directory, one) && !f_path(right, sizeof(right), ref->directory, other) && !f_hash(left, digests[0]) && !f_hash(right, digests[1]) && !strcmp(digests[0], digests[1]);
}
static bool changed(const struct epic_ref *ref) { return !same_file(ref, "draft.json", "approved.json"); }
/* One word for how the epic as a whole stands. */
static const char *stands(const struct epic_ref *ref) {
    if (epic_has(ref, "landed")) return "landed";
    if (!epic_has(ref, "approved.json")) return "proposed";
    if (changed(ref)) return "changed";
    return epic_has(ref, "finished") ? "finished" : epic_has(ref, "paused") ? "paused" : "running";
}
/* What the user can do about the epic as a whole. */
static void say_next(const struct epic_ref *ref) {
    const char *id = ref->id; char tree[F_PATH], line[600], *branch;
    putchar('\n');
    if (epic_has(ref, "landed")) {
        f_record_copy(ref->directory, "landed", line, sizeof(line));
        if ((branch = strchr(line, '\t'))) { branch++; branch[strcspn(branch, "\t")] = '\0'; }
        printf("Landed in %s.\n", branch ? branch : "");
    } else if (!epic_has(ref, "approved.json")) printf("Not approved yet: hydra epic show %s, then hydra epic approve %s\n", id, id);
    else if (!epic_tree(ref, tree)) printf("The worktree of its branch is gone: hydra resume %s-epic\n", id);
    else if (epic_has(ref, "finished")) printf("Every part is done. Land it with: hydra epic land %s\n", id);
    else if (epic_has(ref, "paused")) printf("Paused: nothing new starts until hydra epic continue %s\n", id);
    else if (changed(ref)) printf("A changed version waits for you: hydra epic show %s, then hydra epic approve %s\n", id, id);
}
int epic_status_print(const struct epic_ref *ref) {
    struct epic *epic = calloc(1, sizeof(*epic)); const bool open = epic && epic_open(ref, epic);
    if (open) { epic_status(epic); say_next(ref); epic_free(epic); }
    free(epic);
    return open ? 0 : 1;
}
static int status(struct f_caller *by, int argc, char **argv) {
    const char *name = ""; bool json = false; struct epic_ref ref = {.by = *by}; struct epic *epic; json_object *answer = NULL; int code = 1;
    const struct f_option options[] = {{.name = "--json", .flag = &json}, {.name = NULL}};
    if (!epic_words(by, &(struct epic_words){options, &name, 1, "name at most one epic"}, argc, argv) || !epic_meant(&ref, name)) return 1;
    if (!json) return epic_status_print(&ref);
    if (!(epic = calloc(1, sizeof(*epic)))) return 1;
    if (epic_open(&ref, epic)) { code = f_emit(answer = epic_json(epic)); epic_free(epic); }
    json_object_put(answer); free(epic);
    return code;
}
/* Gives every epic that was not removed to show. */
static bool each_epic(const struct f_caller *by, void (*show)(const struct epic_ref *ref, struct epic *epic)) {
    char epics[F_PATH]; struct f_names names; struct epic *epic = calloc(1, sizeof(*epic)); struct epic_ref ref;
    if (!epic || f_path(epics, sizeof(epics), by->records, "epics") || !f_names_load(&names, epics, "")) { free(epic); return f_say_failed(by); }
    for (size_t i = 0; i < names.count; i++) if (epic_ref_to(&ref, by, names.names[i]) && epic_has(&ref, "draft.json") && !epic_has(&ref, "removed")) show(&ref, epic);
    f_names_free(&names); free(epic);
    return true;
}
static void list_row(const struct epic_ref *ref, struct epic *epic) {
    static const char *const words[][2] = {{"proposed", "not approved"}, {"changed", "new version"}, {"finished", "ready to land"}}; const char *state = stands(ref);
    if (!epic_open(ref, epic)) return;
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) if (!strcmp(state, words[i][0])) state = words[i][1];
    printf("%-24s  %-13s  %zu/%zu done  ", ref->id, state, epic->done, epic->count);
    epic_line(epic->goal, 60);
    putchar('\n');
    epic_free(epic);
}
static int list(struct f_caller *by, int argc, char **argv) {
    (void)argv;
    if (argc) return epic_misused(by, "list takes no arguments") ? 0 : 1;
    return f_caller_project(by) && each_epic(by, list_row) ? 0 : 1;
}
static void head_branch(const struct epic_ref *ref, const char *name, char branch[512]) {
    char id[64], head[F_PATH];
    *branch = '\0';
    f_record_copy(ref->directory, name, id, sizeof(id));
    if (*id && !f_format(head, sizeof(head), "%s/heads/%s", ref->by.records, id)) f_record_copy(head, "branch", branch, 512);
}
static void page(const struct epic_ref *ref, struct epic *epic) {
    char tree[F_PATH], owner[512], branch[512];
    if (!epic_tree(ref, tree)) {
        /* A landed epic is history once its worktree is gone. */
        if (epic_has(ref, "landed") || !epic_checkout(&ref->by, tree)) return;
    }
    head_branch(ref, "owner", owner); head_branch(ref, "head", branch);
    /* One that cannot be read must not hide the others. */
    if (epic_load(epic, ref->by.records, ref->id, epic_has(ref, "approved.json") ? "approved.json" : "draft.json", tree)) epic_page(epic, stands(ref), owner, branch);
    epic_free(epic);
}
static int tui_data(struct f_caller *by, int argc, char **argv) {
    (void)argc; (void)argv;
    puts("HYDRA_EPICS\t1");
    by->quiet = true;
    if (f_caller_project(by)) (void)each_epic(by, page);
    puts("END");
    return 0;
}

/* --- pause, continue, measure and notes --- */

static int pause_epic(struct f_caller *by, int argc, char **argv) {
    struct epic_ref ref = {.by = *by};
    if (!f_by_user(by, "pause an epic", "do it from your own terminal") || !one_epic(&ref, argc, argv) || !epic_approved(&ref)) return 1;
    if (!f_record_put_number(ref.directory, "paused", (int64_t)time(NULL))) return f_say_failed(by) ? 0 : 1;
    printf("Paused %s: parts that run finish, and no other starts until hydra epic continue %s\n", ref.id, ref.id);
    return 0;
}
static int continue_epic(struct f_caller *by, int argc, char **argv) {
    struct epic_ref ref = {.by = *by};
    if (!f_by_user(by, "continue an epic", "do it from your own terminal") || !one_epic(&ref, argc, argv) || !epic_approved(&ref)) return 1;
    epic_forget(ref.directory, "paused");
    return epic_advance(&ref, true) ? epic_status_print(&ref) : 1;
}
static bool has_criteria(const struct epic_ref *ref) {
    char file[F_PATH]; json_object *epic = f_path(file, sizeof(file), ref->directory, "approved.json") ? NULL : plan_read(file); const bool has = f_field(epic, "done_when") != NULL;
    json_object_put(epic);
    return has || f_say_no(&ref->by, "no_criteria", "ask its agent to publish it again with criteria for the goal; see hydra epic schema", "the epic %s has no done_when", ref->id);
}
static int measure(struct f_caller *by, int argc, char **argv) {
    struct epic_ref ref = {.by = *by}; char tree[F_PATH], commit[COMMIT], see[F_PATH + 100];
    if (!one_epic(&ref, argc, argv) || !epic_approved(&ref) || !has_criteria(&ref)) return 1;
    if (!epic_tree(&ref, tree)) return epic_tree_missing(&ref) ? 0 : 1;
    if (!commit_of(tree, "HEAD", commit)) return 1;
    if (epic_measure_goal(&ref, true, EPIC_MEASURE_TRIES) && !epic_goal_due(&ref)) return epic_status_print(&ref);
    if (f_format(see, sizeof(see), "see the files in %s/goal/%s", ref.directory, commit)) *see = '\0';
    return f_say_no(by, "not_measured", see, "the criteria of the goal could not all be run") ? 0 : 1;
}
static int notes(struct f_caller *by, int argc, char **argv) {
    struct epic_ref ref = {.by = *by}; char file[F_PATH]; json_object *epic; bool good;
    if (!one_epic(&ref, argc, argv) || f_path(file, sizeof(file), ref.directory, epic_has(&ref, "approved.json") ? "approved.json" : "draft.json")) return 1;
    epic = plan_read(file); good = epic && epic_notes_print(ref.directory, epic);
    json_object_put(epic);
    return good || f_say_failed(by) ? 0 : 1;
}
static int schema(struct f_caller *by, int argc, char **argv) {
    static const char *const lines[] = {
#include "epic_schema.inc"
    };
    (void)argv;
    if (argc) return epic_misused(by, "schema takes no arguments") ? 0 : 1;
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) fputs(lines[i], stdout);
    return 0;
}

/* --- what Hydra calls itself --- */

/* --advance <epic> <run, or "-">: the end of a part's run takes the epic on. */
static int advance(struct f_caller *by, int argc, char **argv) { return argc == 2 ? epic_advance_after(by, argv[0], argv[1]) : 2; }
/* --measure <epic>: apart from the command that merged. */
static int measure_apart(struct f_caller *by, int argc, char **argv) {
    struct epic_ref ref;
    if (argc != 1) return 2;
    return f_caller_project(by) && epic_ref_to(&ref, by, argv[0]) && epic_measure_goal(&ref, false, 200) ? 0 : 1;
}

int epic_command(int argc, char **argv) {
    static const struct { const char *name; int (*run)(struct f_caller *by, int argc, char **argv); } actions[] = {
        {"new", epic_new}, {"list", list}, {"show", epic_review}, {"approve", epic_approve}, {"status", status}, {"pause", pause_epic}, {"continue", continue_epic}, {"retry", epic_retry}, {"replan", epic_replan},
        {"done", epic_done}, {"measure", measure}, {"notes", notes}, {"decide", epic_decision}, {"steer", epic_verdict_give}, {"land", epic_land}, {"remove", epic_remove}, {"schema", schema}, {"propose", epic_propose},
        {"--tui-data", tui_data}, {"--advance", advance}, {"--measure", measure_apart}};
    struct f_caller by = {.command = "epic"}; int code;
    if (!argc) return f_say_no(&by, "invalid_arguments", "run hydra epic --help", "name an action, such as status") ? 0 : 1;
    for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) {
        if (strcmp(argv[0], actions[i].name)) continue;
        code = actions[i].run(&by, argc - 1, argv + 1);
        return f_stopped ? 128 + f_stopped : code;
    }
    return f_say_no(&by, "invalid_arguments", "run hydra epic --help", "unknown epic command '%s'", argv[0]) ? 0 : 1;
}
