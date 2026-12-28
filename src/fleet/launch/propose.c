#define _XOPEN_SOURCE 700
#include "fleet/launch/launch.h"
#include "fleet/plan/plan.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* hydra plan propose: an agent publishes a plan. Its files are private copies
 * beside the draft, and the source checkout is neither read nor written. */

#define USAGE "Usage: hydra workflow plan propose <draft.json> [--branch <head>] [--asset NAME=FILE]..."
struct proposal { const char *draft, *branch; char *assets[PLAN_ASSETS]; size_t count; };

static bool say(const char *problem) { fprintf(stderr, "%s\n", problem); return false; }
static bool asset(struct proposal *proposal, char *text) {
    const char *value = strchr(text, '=');
    if (!value || value == text || !value[1]) return say("Each --asset takes NAME=FILE, where NAME is a plan ID.");
    if (strchr(text, '\n')) return say("Asset paths cannot contain newlines.");
    if (proposal->count == PLAN_ASSETS) return say("A proposal carries at most 16 assets.");
    proposal->assets[proposal->count++] = text;
    return true;
}
static bool words(struct proposal *proposal, int argc, char **argv) {
    if (argc < 1 || argc % 2 == 0) return say(USAGE);
    proposal->draft = argv[0];
    for (int i = 1; i < argc; i += 2) {
        if (!strcmp(argv[i], "--asset")) { if (!asset(proposal, argv[i + 1])) return false; }
        else if (strcmp(argv[i], "--branch") || proposal->branch) return say(USAGE);
        else proposal->branch = argv[i + 1];
    }
    return true;
}

/* An agent of an earlier conversation must not replace the draft of this one. */
static bool owns(const struct plan_head *head) {
    const char *id = getenv("HYDRA_HEAD_ID"), *instance = getenv("HYDRA_INSTANCE_ID");
    if ((!id || !*id || !strcmp(id, head->head.id)) && (!instance || !*instance || !strcmp(instance, head->instance))) return true;
    return say("Proposal refused: this agent no longer owns the selected head instance.");
}
static bool accepted(json_object *answer, const char *asset_name) {
    bool good = json_object_get_boolean(f_field(answer, "ok"));
    if (!good && asset_name) fprintf(stderr, "Asset %s refused: ", asset_name);
    if (!good) fprintf(stderr, "%s\n", json_object_to_json_string_ext(answer, JSON_C_TO_STRING_PLAIN));
    json_object_put(answer);
    return good;
}
static bool stage(const struct proposal *proposal, const char *scratch) {
    char assets[F_PATH], draft[F_PATH];
    if (!f_record_make(scratch, "assets") || f_path(assets, sizeof(assets), scratch, "assets") || f_path(draft, sizeof(draft), scratch, "draft.json")) return false;
    for (size_t i = 0; i < proposal->count; i++) {
        char *file = strchr(proposal->assets[i], '=');
        *file++ = '\0';
        if (!accepted(plan_proposal_asset(proposal->assets[i], file, assets), proposal->assets[i])) return false;
    }
    return accepted(plan_proposal_copy(proposal->draft, draft, assets), NULL);
}
/* The assets go first: a draft never names one that is not there. */
static bool publish(const char *scratch, const char *planning) {
    static const char *const names[] = {"assets", "draft.json"}; char from[F_PATH], to[F_PATH], previous[F_PATH];
    if (f_path(previous, sizeof(previous), planning, ".assets.previous") || f_path(to, sizeof(to), planning, "assets") ||
        (f_present(previous) != F_MISSING && f_remove_tree(previous)) || (f_present(to) != F_MISSING && rename(to, previous))) return false;
    for (size_t i = 0; i < 2; i++)
        if (f_path(from, sizeof(from), scratch, names[i]) || f_path(to, sizeof(to), planning, names[i]) || rename(from, to)) return false;
    if (f_present(previous) != F_MISSING) (void)f_remove_tree(previous);
    /* A new draft answers any earlier request for changes. */
    if (!f_path(from, sizeof(from), planning, "returned")) (void)unlink(from);
    if (!f_path(from, sizeof(from), planning, "feedback")) (void)unlink(from);
    return true;
}

/* Tells the agent whether its draft passes the project's plan policy and, if
 * not, what to fix. The checkout is looked at when the user reviews the plan. */
static json_object *check(const struct plan_head *head, const char *scratch) {
    char draft[F_PATH], policy[F_PATH], assets[F_PATH];
    char *argv[] = {(char *)"check", draft, policy, (char *)"--assets-dir", assets, NULL};
    if (!plan_head_policy(head->head.directory, scratch, true) || f_path(draft, sizeof(draft), head->planning, "draft.json") ||
        f_path(policy, sizeof(policy), scratch, "policy.json") || f_path(assets, sizeof(assets), head->planning, "assets")) return NULL;
    return plan_check_cli(5, argv);
}
static int checked(const struct plan_head *head, const char *scratch, const char *saved) {
    json_object *answer = check(head, scratch), *problems = f_field(f_field(answer, "data"), "diagnostics"); int status = 0;
    if (json_object_get_boolean(f_field(answer, "ok")))
        printf("Proposal saved for %s; it passes the project's plan policy. The user reviews it with hydra plan show and approves it with hydra plan approve, or in the control centre. Nothing has run.\n", saved);
    else if (json_object_is_type(problems, json_type_array) && json_object_array_length(problems)) {
        printf("Proposal saved for %s, but it does not pass the project's plan policy yet:\n", saved);
        plan_diagnostics_print(answer, stdout);
        puts("Fix the plan and publish it again; it cannot be approved as it is. Nothing has run.");
        status = PROPOSE_FAILS_POLICY;
    } else {
        printf("Proposal saved for %s. Hydra could not check it against the project's plan policy; the user will see any problem when reviewing it. Nothing has run.\n", saved);
        status = PROPOSE_UNCHECKED;
    }
    json_object_put(answer);
    return status;
}
static int published(const struct proposal *proposal, const struct plan_head *head, const char *scratch) {
    int64_t revision = f_record_number(head->planning, "revision") + 1; struct hydra_text text = {0}; char *saved; int status;
    /* Each publication is a new revision; an approval is of one of them. */
    if (!f_record_put_number(head->planning, "revision", revision)) return 1;
    hydra_text_format(&text, "%s as revision %" PRId64, proposal->branch, revision);
    if (proposal->count) hydra_text_format(&text, " with %zu asset(s)", proposal->count);
    saved = hydra_text_take(&text);
    status = checked(head, scratch, saved ? saved : proposal->branch);
    free(saved);
    plan_epic_proposed(head->head.directory);
    return status;
}
/* The head is read again under its lock, so that one that was resumed
 * meanwhile keeps its own draft. */
static int propose(const struct proposal *proposal, struct plan_head *head) {
    char scratch[F_PATH]; int status = 1;
    if (!plan_head_load(head, proposal->branch) || !owns(head) || f_path(scratch, sizeof(scratch), head->planning, ".proposal.XXXXXX") || !mkdtemp(scratch)) return 1;
    if (stage(proposal, scratch) && publish(scratch, head->planning)) status = published(proposal, head, scratch);
    (void)f_remove_tree(scratch);
    return status;
}
int plan_propose(int argc, char **argv) {
    char *git[] = {(char *)"git", (char *)"symbolic-ref", (char *)"--quiet", (char *)"--short", (char *)"HEAD", NULL}, *branch = NULL, lock[96];
    struct proposal proposal = {0}; struct plan_head head; int status = 1;
    if (!words(&proposal, argc, argv)) return 2;
    if (!proposal.branch || !*proposal.branch) proposal.branch = branch = f_answer_line(git);
    if (!proposal.branch) return 1;
    if (!plan_head_load(&head, proposal.branch)) (void)say("Select an existing head before proposing a plan.");
    else if (!f_mkdirs(head.planning) && !f_format(lock, sizeof(lock), "head_%s", head.head.id)) {
        if (!f_lock(lock, "publish planning proposal")) (void)say("Error: another command is changing this head; publish the plan again.");
        else { status = propose(&proposal, &head); f_unlock(lock); }
    }
    free(branch);
    return status;
}
