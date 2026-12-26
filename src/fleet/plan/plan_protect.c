#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include "fleet/plan/plan_protect.h"
#include "fleet/review_contract.h"
#include <stdio.h>
#include <string.h>

/* Protected paths. The user marks files in the plan policy; every plan that
 * lands work then ends in a gate that asks the user when the work changes one
 * of them, and passes by itself when it does not. Paths are Git pathspecs: a
 * file, a directory with all below it, or a pattern whose * crosses /. */

static json_object *args_of(json_object *step) { return f_field(step, "args"); }
bool plan_protect_gate(json_object *step) { return plan_human(step) && f_field(args_of(step), "protect"); }

/* Git compares the text, so "./db" or "db//x" would protect nothing. Only the
 * slash after a directory may end a path. */
static bool part_ok(const char *part) {
    size_t length = strcspn(part, "/");
    return length ? strncmp(part, "..", length) || length > 2 : !*part;
}
static bool path_ok(const char *path) {
    size_t length = path ? strlen(path) : 0;
    if (!length || length > PLAN_PROTECT_LENGTH || *path == ':' || *path == '/' || *path == '-' || path[length - 1] == ' ') return false;
    for (const char *part = path; part; part = strchr(part, '/') ? strchr(part, '/') + 1 : NULL)
        if (!part_ok(part)) return false;
    for (; *path; path++) if ((unsigned char)*path < 32 || *path == 127 || *path == '\\') return false;
    return true;
}
bool plan_protect_paths(json_object *paths) {
    if (!plan_list(paths, 1, PLAN_PROTECT_PATHS)) return false;
    for (size_t i = 0; i < json_object_array_length(paths); i++) {
        json_object *path = json_object_array_get_idx(paths, i);
        if (!json_object_is_type(path, json_type_string) || strlen(json_object_get_string(path)) != (size_t)json_object_get_string_len(path) ||
            !path_ok(f_text(path))) return false;
        for (size_t j = 0; j < i; j++) if (!strcmp(f_text(path), f_text(json_object_array_get_idx(paths, j)))) return false;
    }
    return true;
}

static bool covers(json_object *gate, json_object *paths) {
    for (size_t i = 0; i < json_object_array_length(paths); i++)
        if (!plan_has(f_field(args_of(gate), "protect"), f_text(json_object_array_get_idx(paths, i)))) return false;
    return true;
}
/* Without one result branch no gate can stand between the work and landing, as
 * each checked branch can land by itself. A plan that commits nothing is fine. */
static void several_results(json_object *steps, json_object *errors) {
    for (size_t i = 0; i < json_object_array_length(steps); i++)
        if (plan_commits(json_object_array_get_idx(steps, i))) {
            plan_error(errors, "deliverables", "protection_required", "the plan policy protects paths: a plan that commits needs one result branch, the commit of its last step, so that a protect gate can stand before it");
            return;
        }
}
void plan_protect_required(json_object *plan, json_object *policy, json_object *errors) {
    json_object *paths = f_field(policy, "protected"), *steps = f_field(plan, "steps");
    const char *head = plan_result_head(plan);
    bool reach[PLAN_STEPS][PLAN_STEPS];
    int last;
    if (!paths) return;
    if (!head) { several_results(steps, errors); return; }
    plan_reachability(steps, reach, NULL);
    last = plan_last_commit(steps, head, reach);
    for (size_t i = 0; last >= 0 && i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i);
        if (plan_protect_gate(step) && reach[i][last] && !strcmp(f_string(args_of(step), "head"), head) && covers(step, paths)) return;
    }
    plan_error(errors, "steps", "protection_required", "the plan policy protects paths: after the last commit of the result, an approval-wait step on its head has to list all of them in protect");
}

/* Names the changed files, as many as fit; Git quotes unusual names. */
static void question_end(size_t more, bool listed, char *out, size_t size) {
    size_t used = 0;
    if (more) (void)snprintf(out, size, "%s%zu more", listed ? " and " : "", more);
    else *out = '\0';
    used = strlen(out);
    (void)snprintf(out + used, size - used, ". Accept these changes?");
}
static void question(char *files, char *out, size_t size) {
    size_t used, more = 0;
    const char *separator = "";
    (void)snprintf(out, size, "The work changes protected files: ");
    used = strlen(out);
    for (char *next, *file = files; file && *file; file = next) {
        next = strchr(file, '\n');
        if (next) *next++ = '\0';
        if (more || used + strlen(separator) + strlen(file) + 64 > size) { more++; continue; }
        (void)snprintf(out + used, size - used, "%s%s", separator, file);
        used += strlen(out + used); separator = ", ";
    }
    question_end(more, *separator != '\0', out + used, size - used);
}
int plan_protect_question(json_object *step, const char *worktree, const char *base, const char *commit, char *out, size_t size) {
    json_object *paths = f_field(args_of(step), "protect");
    char specs[PLAN_PROTECT_PATHS][PLAN_PROTECT_LENGTH + 16U], *argv[PLAN_PROTECT_PATHS + 16U] = {
        (char *)"git", (char *)"-C", (char *)worktree, (char *)"-c", (char *)"core.quotePath=false", (char *)"diff", (char *)"--name-only",
        (char *)"--no-renames", (char *)"--no-ext-diff", (char *)"--ignore-submodules=none", (char *)base, (char *)commit, (char *)"--"};
    struct f_capture capture = {0};
    size_t n = 13;
    int asks = -1;
    if (!plan_protect_paths(paths)) return -1;
    for (size_t i = 0; i < json_object_array_length(paths); i++) {
        (void)snprintf(specs[i], sizeof(specs[i]), ":(top,icase)%s", f_text(json_object_array_get_idx(paths, i)));
        argv[n++] = specs[i];
    }
    argv[n] = NULL;
    if (review_git_hermetic() && !f_run(argv, NULL, 0, 30, &capture) && !capture.status && capture.out) {
        asks = capture.out[0] != '\0';
        if (asks) question(capture.out, out, size);
    }
    f_capture_free(&capture);
    return asks;
}
