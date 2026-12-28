#define _XOPEN_SOURCE 700
#include "fleet/exec/exec.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/process.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The head that a command is about. */
struct subject { struct f_caller caller; struct exec_head found; char base[256]; };
static void subject_free(struct subject *subject) { free(subject->found.branch); }
static bool usage(const struct f_caller *caller, const char *format, const char *what) {
    struct hydra_text text = {0}; char *recovery; bool result;
    hydra_text_format(&text, "run hydra %s <head> --json", caller->command);
    recovery = hydra_text_take(&text);
    result = f_say_no(caller, "invalid_input", recovery ? recovery : "", format, what);
    free(recovery);
    return result;
}
/* <head>, and then options. */
static bool subject_load(struct subject *subject, const struct f_option *options, int argc, char **argv) {
    const struct f_caller *caller = &subject->caller; struct f_heads heads; bool found;
    f_caller_json(&subject->caller, &argc, argv);
    if (!argc || !*argv[0] || *argv[0] == '-') return usage(caller, "%s", "head is required");
    if (!f_options(caller, options, argc - 1, argv + 1)) return false;
    found = f_heads_load(&heads) && exec_head_load(&subject->found, &heads, argv[0]);
    f_heads_free(&heads);
    f_record_copy(subject->found.head.directory, "base-ref", subject->base, sizeof(subject->base));
    return found || f_say_no(caller, "not_found", "inspect with hydra list", "Head '%s' is unavailable", argv[0]);
}
static void say_start(const struct subject *subject) {
    printf("{\"schema_version\":1,\"ok\":true,\"command\":\"%s\",\"data\":{\"branch\":", subject->caller.command);
    f_print_json(subject->found.branch);
}
static void say_text(const char *name, const char *value) { printf(",\"%s\":", name); f_print_json(value); }
static bool has_tree(const struct subject *subject) {
    struct stat info; struct hydra_text text = {0}; char *recovery;
    if (*subject->base && !stat(subject->found.worktree, &info) && S_ISDIR(info.st_mode)) return true;
    hydra_text_format(&text, "run hydra lifecycle %s", subject->found.branch);
    recovery = hydra_text_take(&text);
    (void)f_say_no(&subject->caller, "worktree_unavailable", recovery ? recovery : "", *subject->base ? "worktree is unavailable" : "the head has no recorded base");
    free(recovery);
    return false;
}

/* --- diff --- */

static int say_diff(const struct subject *subject, const char *mode, const char *option) {
    const char *const args[] = {"-c", "core.quotePath=false", "diff", option ? option : subject->base, option ? subject->base : "--", option ? "--" : NULL, NULL}, *const patch[] = {"diff", subject->base, "--", NULL};
    struct git git; char *output; bool good;
    if (!git_open(&git, subject->found.worktree, STDERR_FILENO, option ? args : patch)) return 1;
    output = exec_output(git.out);
    good = !git_close(&git) && output;
    if (good && subject->caller.json) { say_start(subject); say_text("base_ref", subject->base); say_text("mode", mode); say_text("output", output); puts("}}"); }
    else if (good) puts(output);
    free(output);
    return good ? 0 : 1;
}
int diff_command(int argc, char **argv) {
    struct subject subject = {.caller = {.command = "diff"}}; bool stat = false, names = false; int status = 1;
    const struct f_option options[] = {{.name = "--stat", .flag = &stat}, {.name = "--name-only", .flag = &names}, {.name = NULL}};
    f_git_isolate_config();
    if (subject_load(&subject, options, argc, argv) && has_tree(&subject))
        status = say_diff(&subject, names ? "name-only" : stat ? "stat" : "patch", names ? "--name-only" : stat ? "--stat" : NULL);
    subject_free(&subject);
    return status;
}

/* --- review --- */

struct counts { int64_t ahead, behind, dirty, files, insertions, deletions; bool clean; };
static int64_t lines_of(struct git *git) {
    char *line = NULL; size_t size = 0; int64_t lines = 0;
    while (getline(&line, &size, git->out) > 0) lines++;
    free(line);
    return lines;
}
/* Git writes "-" for the lines of a binary file. */
static void count_changes(struct git *git, struct counts *counts) {
    char *line = NULL; size_t size = 0; int64_t added, removed;
    while (getline(&line, &size, git->out) > 0) {
        counts->files++;
        if (sscanf(line, "%" SCNd64 "\t%" SCNd64, &added, &removed) == 2) { counts->insertions += added; counts->deletions += removed; }
    }
    free(line);
}
/* Git answers all four questions at once. */
enum { DISTANCE, STATUS, CHANGES, SPACES, QUESTIONS };
static size_t ask(const struct subject *subject, struct git git[QUESTIONS]) {
    const char *base = subject->base; char range[300]; size_t asked = 0;
    const char *const questions[QUESTIONS][5] = {{"rev-list", "--left-right", "--count", range, NULL}, {"status", "--porcelain=v1", NULL}, {"diff", "--numstat", base, "--", NULL}, {"diff", "--check", base, "--", NULL}};
    if (f_format(range, sizeof(range), "%s...HEAD", base)) return 0;
    while (asked < QUESTIONS && git_open(&git[asked], subject->found.worktree, asked == CHANGES ? STDERR_FILENO : -1, questions[asked])) asked++;
    return asked;
}
static bool distance(struct git *git, struct counts *counts) {
    char line[64];
    return fgets(line, sizeof(line), git->out) && sscanf(line, "%" SCNd64 "%" SCNd64, &counts->behind, &counts->ahead) == 2;
}
static bool count(const struct subject *subject, struct counts *counts) {
    struct git git[QUESTIONS]; size_t asked = ask(subject, git); int status[QUESTIONS] = {0}; bool good = asked == QUESTIONS;
    if (good) { good = distance(&git[DISTANCE], counts); counts->dirty = lines_of(&git[STATUS]); count_changes(&git[CHANGES], counts); }
    for (size_t i = 0; i < asked; i++) status[i] = git_close(&git[i]);
    counts->clean = !status[SPACES];
    return (good && !status[DISTANCE] && !status[STATUS] && !status[CHANGES]) ||
        f_say_no(&subject->caller, "git_failed", "run git status in its worktree", "Git could not compare '%s' with its base", subject->found.branch);
}
static void say_review(const struct subject *subject, const struct counts *c) {
    if (subject->caller.json) {
        say_start(subject); say_text("base_ref", subject->base);
        printf(",\"ahead\":%" PRId64 ",\"behind\":%" PRId64 ",\"dirty_paths\":%" PRId64 ",\"changed_files\":%" PRId64 ",\"insertions\":%" PRId64 ",\"deletions\":%" PRId64 ",\"diff_check_passed\":%s}}\n",
            c->ahead, c->behind, c->dirty, c->files, c->insertions, c->deletions, c->clean ? "true" : "false");
        return;
    }
    printf("Review evidence for %s\n  base: %s\n  ahead/behind: %" PRId64 "/%" PRId64 "\n  dirty paths: %" PRId64 "\n  changed files: %" PRId64 " (+%" PRId64 "/-%" PRId64 ")\n  diff check passed: %s\n",
        subject->found.branch, subject->base, c->ahead, c->behind, c->dirty, c->files, c->insertions, c->deletions, c->clean ? "true" : "false");
}
static const struct f_option no_options[] = {{.name = NULL}};
int review_command(int argc, char **argv) {
    struct subject subject = {.caller = {.command = "review"}}; struct counts counts = {0}; int status = 1;
    f_git_isolate_config();
    if (subject_load(&subject, no_options, argc, argv) && has_tree(&subject) && count(&subject, &counts)) { say_review(&subject, &counts); status = 0; }
    subject_free(&subject);
    return status;
}

/* --- provenance --- */

/* Where the head came from, in its record or in that of its instance. */
struct origin { const char *line, *file, *json; bool instance, number; };
static const struct origin origins[] = {
    {"hydra-version", "hydra-version", "hydra_version", false, false}, {"git-version", "git-version", NULL, false, false}, {"tmux-version", "tmux-version", NULL, false, false},
    {"base-ref", "base-ref", "base_ref", false, false}, {"task-hash", "task-hash", "task_hash", false, false}, {"task-bytes", "task-bytes", "task_bytes", false, true},
    {"trusted-config-hash", "trusted-config-hash", "trusted_config_hash", false, false}, {"lifecycle-sources", "lifecycle-sources", NULL, false, false},
    {"profile", "resolved-profile", "profile", true, false}, {"profile-executable", "profile-executable", NULL, true, false}, {"profile-version", "profile-version", "profile_version", true, false}};
static void say_origin(const struct origin *origin, const char *directory, bool json) {
    char *value = f_record_text(directory, origin->file);
    if (!json) printf("  %s: %s\n", origin->line, value ? value : "");
    else if (origin->json && origin->number) printf(",\"%s\":%" PRId64, origin->json, f_record_number(directory, origin->file));
    else if (origin->json) say_text(origin->json, value ? value : "");
    free(value);
}
static int say_provenance(const struct subject *subject) {
    const struct exec_head *found = &subject->found; char head[F_PATH], instance[F_PATH]; bool json = subject->caller.json;
    if (f_format(head, sizeof(head), "%s/provenance", found->head.directory) || f_format(instance, sizeof(instance), "%s/instances/%s", found->head.directory, found->instance)) return 1;
    if (!f_record_directory(found->head.directory, "provenance")) return !f_say_no(&subject->caller, "unavailable", "resume or recreate the head to capture provenance", "provenance is unavailable for this migrated head");
    if (json) { say_start(subject); say_text("project_id", found->head.project); say_text("head_id", found->head.id); say_text("instance_id", found->instance); }
    /* Exact identity and paths are here, not in the banner of the session. */
    else printf("Provenance for %s\n  project-id: %s\n  head-id: %s\n  instance-id: %s\n  worktree: %s\n  state-dir: %s\n", found->branch, found->head.project, found->head.id, found->instance, found->worktree, found->head.directory);
    for (size_t i = 0; i < sizeof(origins) / sizeof(*origins); i++) say_origin(&origins[i], origins[i].instance ? instance : head, json);
    if (json) puts("}}");
    else if (f_record_file(instance, "launcher")) printf("  launcher: %s/launcher\n", instance);
    return 0;
}
int provenance_command(int argc, char **argv) {
    struct subject subject = {.caller = {.command = "provenance"}}; int status = 1;
    if (subject_load(&subject, no_options, argc, argv)) status = say_provenance(&subject);
    subject_free(&subject);
    return status;
}
