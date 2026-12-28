#define _XOPEN_SOURCE 700
#include "fleet/epics/epics.h"
#include "fleet/claims/claims.h"
#include "fleet/head/head.h"
#include "fleet/launch/launch.h"
#include "fleet/planning/planning.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PARALLEL 2

/* What the user approves: a copy of the draft and the policy in scratch, and
 * the digest of both with how many parts run at a time. */
struct review {
    const struct epic_ref *ref; int64_t parallel, plans;
    char scratch[F_PATH], policy[F_PATH], compiled[F_PATH], root[F_PATH], digest[65];
    json_object *epic; struct f_names branches, twice; /* that the plans create, and more than once */
};

/* --- the parts, in words --- */

static bool started(const struct epic_ref *ref, const char *part) {
    char own[F_PATH];
    return !f_format(own, sizeof(own), "%s/parts/%s", ref->directory, part) && (f_record_file(own, "launch") || f_record_file(own, "head") || f_record_file(own, "done"));
}
static bool add_branch(void *context, const char *branch) {
    struct review *review = context;
    for (size_t i = 0; i < review->branches.count; i++) if (!strcmp(review->branches.names[i], branch)) return names_add(&review->twice, branch);
    return names_add(&review->branches, branch);
}
static bool plan_shown(struct review *review, const char *part) {
    char digest[65]; json_object *answer, *compiled;
    if (!epic_compile(&(struct epic_plan){.epic = review->epic, .part = part, .policy = review->policy, .root = review->root, .attempt = 1}, review->scratch, digest, &answer)) {
        fprintf(stderr, "The plan of %s cannot be approved:\n", part);
        if (answer) plan_diagnostics_print(answer, stderr);
        json_object_put(answer);
        return false;
    }
    json_object_put(answer);
    if (plan_operation((char *const[]){(char *)"summary", review->compiled, NULL}) || !(compiled = plan_read(review->compiled))) return false;
    plan_branches(compiled, add_branch, review);
    json_object_put(compiled);
    return true;
}
static bool part_shown(struct review *review, json_object *part) {
    const char *id = f_string(part, "id");
    printf("\n=== ");
    epic_heading(part);
    if (started(review->ref, id)) puts("This part has started; approving does not change it.");
    else if (json_object_get_boolean(f_field(part, "milestone"))) puts("A milestone: an agent reviews here whether the epic is on course. The parts that need it start when it says so, and wait for you when it does not.");
    else if (f_field(part, "plan")) return plan_shown(review, id);
    else if (review->plans) printf("An agent plans this part when its turn comes. Its plan starts without you when it passes the plan policy and pushes nothing; at most %lld plans start so.\n", (long long)review->plans);
    else puts("The epic stops here: an agent plans this part with you, and you approve that plan.");
    return true;
}
static bool criteria_shown(const struct review *review) {
    json_object *rules, *refused;
    if (!f_field(review->epic, "done_when")) return true;
    rules = plan_read(review->policy); refused = epic_criteria_refused(review->epic, rules);
    json_object_put(rules);
    if (refused) {
        fputs("The criteria of the goal cannot be approved:\n", stderr);
        plan_diagnostics_print(refused, stderr);
        json_object_put(refused);
        return false;
    }
    puts("\n=== The goal is measured by these commands, on the epic's branch after every merge");
    epic_criteria_print(review->epic);
    return true;
}
static bool branches_differ(struct review *review) {
    struct hydra_text list = {0}; char *text;
    if (!review->twice.count) return true;
    names_order(&review->twice);
    for (size_t i = 0; i < review->twice.count; i++) hydra_text_format(&list, "%s%s", i ? " " : "", review->twice.names[i]);
    text = hydra_text_take(&list);
    (void)f_say_no(&review->ref->by, "duplicate_branch", "ask the agent to give them different names", "two parts create the same branch: %s", text ? text : "");
    free(text);
    return false;
}

/* --- the whole --- */

/* What the approval binds. */
static bool bound(struct review *review, const char *draft) {
    char *policy = f_read(review->policy, F_LIMIT), *text; struct hydra_text whole = {0}; bool done;
    hydra_text_format(&whole, "%s%s%lld\n", draft, policy ? policy : "", (long long)review->parallel);
    text = hydra_text_take(&whole);
    if ((done = policy && text)) f_sha256_text(text, strlen(text), review->digest);
    free(policy); free(text);
    return done || f_say_failed(&review->ref->by);
}
/* What is shown is what is stored, whatever is published meanwhile. */
static bool copied(struct review *review) {
    char from[F_PATH], to[F_PATH], *draft = f_path(from, sizeof(from), review->ref->directory, "draft.json") ? NULL : f_read(from, F_LIMIT); bool done;
    done = draft && !f_path(to, sizeof(to), review->scratch, "draft.json") && !f_write(to, draft, strlen(draft), true) && (review->epic = plan_read(to)) != NULL;
    done = (done || f_say_failed(&review->ref->by)) && bound(review, draft);
    free(draft);
    return done;
}
static bool opened(struct review *review) {
    const struct epic_ref *ref = review->ref;
    if (!plan_scratch(ref->directory, ".review.XXXXXX", review->scratch)) return f_say_failed(&ref->by);
    return epic_policy(ref, review->scratch) && !f_path(review->policy, F_PATH, review->scratch, "policy.json") && !f_path(review->compiled, F_PATH, review->scratch, "compiled.json") &&
        (epic_tree(ref, review->root) || epic_checkout(&ref->by, review->root)) && copied(review);
}
static void closed(struct review *review) {
    json_object_put(review->epic); f_names_free(&review->branches); f_names_free(&review->twice);
    if (*review->scratch) (void)f_remove_tree(review->scratch);
}
/* Prints what approving would run. False when a plan cannot start. */
static bool shown(struct review *review) {
    json_object *parts = f_field(review->epic, "parts"); size_t order[PLAN_STEPS], count = plan_order(parts, order);
    printf("Epic %s: ", review->ref->id);
    epic_line(f_string(review->epic, "goal"), EPIC_GOAL_LIMIT);
    puts("\nBesides its own instructions, every agent of a part hears this goal, what measures it, what the parts it needs left for it and the decisions so far (hydra epic notes).");
    for (size_t i = 0; i < count; i++) if (!part_shown(review, json_object_array_get_idx(parts, order[i]))) return false;
    if (!criteria_shown(review) || !branches_differ(review)) return false;
    printf("\nAt most %lld parts run at a time on each computer. Results collect on the branch %s-epic; your checkout changes only when you land it.\n", (long long)review->parallel, review->ref->id);
    return true;
}
static int64_t parallel_of(const struct epic_ref *ref) { const int64_t given = f_record_number(ref->directory, "parallel"); return given ? given : PARALLEL; }
int epic_review(struct f_caller *by, int argc, char **argv) {
    const char *name = ""; const struct f_option none[] = {{.name = NULL}}; struct epic_ref ref = {.by = *by}; struct review review = {.ref = &ref}; bool good;
    if (!epic_words(by, &(struct epic_words){none, &name, 1, "name at most one epic"}, argc, argv) || !epic_meant(&ref, name)) return 1;
    review.parallel = parallel_of(&ref);
    if ((good = opened(&review) && shown(&review))) {
        if (f_record_is(ref.directory, "approved", review.digest)) printf("You approved this. Follow it with: hydra epic status %s\n", ref.id);
        else printf("Approve it with: hydra epic approve %s\nAutomation passes --accept %s\n", ref.id, review.digest);
    }
    closed(&review);
    return good ? 0 : 1;
}

/* --- approve --- */

/* Where the epic starts: the checkout, or the branch of the epic it is a part
 * of. */
static bool start_of(const struct epic_ref *ref, char from[F_PATH]) {
    struct epic_outer outer; struct epic_ref whole; char next[200];
    if (!epic_outer(ref, &outer)) return epic_checkout(&ref->by, from);
    if (epic_ref_to(&whole, &ref->by, outer.id) && !epic_has(&whole, "landed") && !epic_has(&whole, "removed") && epic_tree(&whole, from)) return true;
    if (f_format(next, sizeof(next), "see hydra epic status %s", outer.id)) *next = '\0';
    return f_say_no(&ref->by, "outer_missing", next, "the epic %s, which %s is a part of, has no branch to start from", outer.id, ref->id);
}
/* The epic's branch, with a worktree of its own. */
static bool has_head(const struct epic_ref *ref) {
    char tree[F_PATH], branch[256], from[F_PATH], log[F_PATH], *why; struct f_head head; struct epic_spawn spawn = {.directory = from, .branch = branch, .profile = "", .headless = true};
    if (epic_tree(ref, tree)) return true;
    if (epic_has(ref, "head")) return epic_tree_missing(ref);
    if (f_format(branch, sizeof(branch), "%s-epic", ref->id) || f_path(log, sizeof(log), ref->directory, "spawn.log")) return f_say_failed(&ref->by);
    /* A branch left from something else would bring its commits into the epic. */
    if (branch_there(branch, false)) return f_say_no(&ref->by, "branch_exists", "rename or delete it, or ask the agent to give the epic another id", "a branch named %s exists already", branch);
    if (!start_of(ref, from)) return false;
    if (epic_apart(log, epic_spawn, &spawn)) {
        why = epic_error_text(log);
        (void)f_say_no(&ref->by, "branch_failed", "fix the cause and approve again", "the branch %s could not be made: %s", branch, why ? why : "");
        free(why);
        return false;
    }
    return (f_head_of_branch(branch, &head) && f_record_put(ref->directory, "head", head.id)) || f_say_failed(&ref->by);
}
/* --accept says nothing but what is wrong. */
static bool looked_at(struct review *review, bool quiet) {
    int null, out; bool good;
    if (!quiet) return shown(review);
    (void)fflush(stdout);
    if ((null = open("/dev/null", O_WRONLY | O_CLOEXEC)) < 0) return false;
    out = dup(STDOUT_FILENO);
    good = out >= 0 && dup2(null, STDOUT_FILENO) >= 0 && shown(review);
    (void)fflush(stdout);
    if (out >= 0) { if (dup2(out, STDOUT_FILENO) < 0) good = false; close(out); }
    close(null);
    return good;
}
static bool agreed(struct review *review, const char *accepted) {
    if (!looked_at(review, *accepted)) return false;
    if (*accepted) return !strcmp(accepted, review->digest) ||
        f_say_no(&review->ref->by, "digest_mismatch", "review it again with hydra epic show", "this is not the epic that digest names: it changed since it was reviewed");
    printf("\nRun this epic? [y/N] ");
    (void)fflush(stdout);
    if (f_answered_yes()) return true;
    puts("Not approved; nothing ran.");
    return false;
}
static bool moved(const struct review *review, const char *from, const char *to) {
    char source[F_PATH], target[F_PATH];
    return !f_path(source, sizeof(source), review->scratch, from) && !f_path(target, sizeof(target), review->ref->directory, to) && !rename(source, target);
}
struct limits { int64_t parallel, retries, plans; };
static bool saved(const struct review *review, const struct limits *limits) {
    const char *directory = review->ref->directory;
    if (limits->retries >= 0 && !f_record_put_number(directory, "retries", limits->retries)) return false;
    if (limits->plans > 0 && !f_record_put_number(directory, "plans", limits->plans)) return false;
    if (!limits->plans) epic_forget(directory, "plans");
    if (limits->plans >= 0) epic_forget(directory, "alone");
    if (!f_record_put_number(directory, "parallel", review->parallel) || !moved(review, "policy.json", "policy.json") || !moved(review, "draft.json", "approved.json") || !f_record_put(directory, "approved", review->digest)) return false;
    epic_forget(directory, "finished"); epic_forget(directory, "paused");
    return true;
}
static bool approve(struct review *review, const char *accepted, const struct limits *limits) {
    const struct epic_ref *ref = review->ref;
    if (!opened(review) || !agreed(review, accepted) || !has_head(ref)) return false;
    if (!saved(review, limits)) return f_say_failed(&ref->by);
    printf("Approved the epic %s.\n", ref->id);
    if (!epic_advance(ref, false)) return false;
    printf("Follow it with: hydra epic status %s\n", ref->id);
    return true;
}
/* A number as the user gives it; -1 for none. */
static bool limit(const struct f_caller *by, const char *text, const char *name, int64_t least, int64_t most, int64_t *number) {
    char *end;
    *number = -1;
    if (!*text) return true;
    if (strlen(text) < 3 && strspn(text, "0123456789") == strlen(text)) *number = strtoll(text, &end, 10);
    return (*number >= least && *number <= most) || epic_misused(by, "%s is a number from %lld to %lld", name, (long long)least, (long long)most);
}
int epic_approve(struct f_caller *by, int argc, char **argv) {
    const char *name = "", *accepted = "", *parallel = "", *retries = "", *plans = ""; struct limits limits; struct epic_ref ref = {.by = *by}; struct review review = {.ref = &ref}; bool good;
    const struct f_option options[] = {{.name = "--accept", .text = &accepted}, {.name = "--parallel", .text = &parallel}, {.name = "--retries", .text = &retries}, {.name = "--plans", .text = &plans}, {.name = NULL}};
    if (!epic_words(by, &(struct epic_words){options, &name, 1, "name at most one epic"}, argc, argv) || !limit(by, parallel, "--parallel", 1, 8, &limits.parallel) ||
        !limit(by, retries, "--retries", 0, EPIC_RETRIES, &limits.retries) || !limit(by, plans, "--plans", 0, 32, &limits.plans) || !f_by_user(by, "approve an epic", "approve it from your own terminal with hydra epic approve")) return 1;
    if (!*accepted && !isatty(STDIN_FILENO))
        return f_say_no(by, "approval_required", "run hydra epic approve in your terminal; automation passes the digest hydra epic show printed", "approving an epic needs a terminal to answer on, or --accept <sha256>") ? 0 : 1;
    if (!epic_meant(&ref, name)) return 1;
    if (epic_has(&ref, "landed")) return f_say_no(by, "epic_closed", "start another with hydra epic new", "this epic is landed") ? 0 : 1;
    review.parallel = limits.parallel > 0 ? limits.parallel : parallel_of(&ref);
    review.plans = limits.plans > 0 ? limits.plans : 0;
    good = approve(&review, accepted, &limits);
    closed(&review);
    return good ? 0 : 1;
}
