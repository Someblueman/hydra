#define _XOPEN_SOURCE 700
#include "fleet/planning/planning.h"
#include "fleet/plan/epic.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* --- which head --- */

static bool proposes(const struct f_head *head) { return f_record_file(head->directory, "planning/draft.json"); }
static bool current_proposes(char branch[512]) {
    char *git[] = {(char *)"git", (char *)"symbolic-ref", (char *)"--quiet", (char *)"--short", (char *)"HEAD", NULL}, *name = f_answer_line(git); struct f_head head;
    bool found = name && *name && f_head_of_branch(name, &head) && f_record_file(head.directory, "current-instance") && proposes(&head) && !f_copy(branch, 512, name);
    free(name);
    return found;
}
static bool only_one(const struct f_caller *by, char branch[512]) {
    struct f_heads heads; struct hydra_text names = {0}; size_t count = 0; char *text; bool good = f_heads_load(&heads);
    for (size_t i = 0; good && i < heads.count; i++) {
        const struct f_head_row *row = &heads.rows[i];
        if (!row->branch || !proposes(&row->head) || !f_record_file(row->head.directory, "current-instance")) continue;
        hydra_text_format(&names, "%s%s", count++ ? " " : "", row->branch);
    }
    f_heads_free(&heads);
    text = hydra_text_take(&names);
    if (!good) (void)f_say_no(by, "not_initialized", "run hydra init", "Hydra project identity is unavailable");
    else if (!count) good = f_say_no(by, "no_proposal", "ask the planning agent to publish one with hydra plan propose", "no head has a proposed plan yet");
    else if (count > 1) good = f_say_no(by, "ambiguous_proposal", "name one: hydra plan show <head>", "several heads have proposed plans: %s", text ? text : "");
    else good = text && !f_copy(branch, 512, text);
    free(text);
    return good;
}
bool draft_find(struct draft *draft, const struct f_caller *by, const char *name) {
    *draft = (struct draft){0};
    if (*name ? f_copy(draft->branch, sizeof(draft->branch), name) != 0 : !current_proposes(draft->branch) && !only_one(by, draft->branch)) return false;
    return plan_head_load(&draft->head, draft->branch);
}

/* --- compiling it --- */

bool plan_scratch(const char *directory, const char *name, char scratch[F_PATH]) {
    if (!f_mkdirs(directory) && !f_format(scratch, F_PATH, "%s/%s", directory, name) && mkdtemp(scratch)) return true;
    *scratch = '\0';
    return false;
}
/* The agents of a part that was planned later hear what the others do. */
static bool complete(struct draft *draft, const char *line) {
    const char *tab = strchr(line, '\t'); char *epic = NULL, records[F_PATH], file[F_PATH]; json_object *plan = NULL; bool saved = true;
    char project[F_PATH], id[64];
    if (tab && f_project_directory(project, id) && (epic = strdup(line))) {
        epic[tab - line] = '\0';
        if (!f_format(records, sizeof(records), "%s/epics/%s", project, epic)) plan = epic_briefed(draft->plan, records, tab + 1);
    }
    free(epic);
    if (!plan) return true;
    saved = !f_path(file, sizeof(file), draft->scratch, "briefed.json") && f_record_put(draft->scratch, "briefed.json", json_object_to_json_string_ext(plan, JSON_C_TO_STRING_PLAIN)) &&
        !f_copy(draft->plan, F_PATH, file);
    json_object_put(plan);
    return saved;
}
static bool find_root(struct draft *draft, const struct f_caller *by) {
    char *epic = plan_head_epic(draft->head.head.directory); bool found = true;
    if (epic) {
        if (!plan_epic_root(draft->head.head.directory, draft->root))
            found = f_say_no(by, "epic_unavailable", "see hydra epic status", "the worktree of the epic that %s plans a part of is not available", draft->branch);
        else if (!complete(draft, epic)) found = f_say_failed(by);
    } else {
        f_project_root(draft->head.head.project, draft->root);
        if (!f_record_directory(draft->root, ".")) found = f_project_checkout(draft->root);
    }
    free(epic);
    return found;
}
static bool compile(struct draft *draft) {
    char policy[F_PATH], assets[F_PATH]; const char *planning = draft->head.planning, *digest; json_object *answer; bool good;
    if (f_path(policy, sizeof(policy), planning, "policy.json") || f_path(assets, sizeof(assets), planning, "assets") || f_path(draft->compiled, F_PATH, draft->scratch, "compiled.json") || chdir(draft->root)) return false;
    answer = plan_compile_files(draft->plan, policy, draft->root, draft->compiled, assets);
    digest = f_string(f_field(answer, "data"), "sha256");
    good = json_object_get_boolean(f_field(answer, "ok")) && digest && !f_copy(draft->digest, sizeof(draft->digest), digest);
    if (!good) {
        fprintf(stderr, "Revision %lld of the plan from %s cannot be approved:\n", (long long)draft->revision, draft->branch);
        plan_diagnostics_print(answer, stderr);
    }
    json_object_put(answer);
    return good;
}
bool draft_open(struct draft *draft, const struct f_caller *by) {
    const char *planning = draft->head.planning;
    if (!f_record_file(planning, "draft.json")) return f_say_no(by, "no_proposal", "ask its agent to publish one with hydra plan propose", "head %s has not proposed a plan", draft->branch);
    if (plan_head_returned(planning)) return f_say_no(by, "proposal_returned", "wait for the agent to publish a new revision", "you asked for changes to this revision of %s's plan", draft->branch);
    draft->revision = f_record_number(planning, "revision");
    if (!draft->revision) draft->revision = 1;
    if (!plan_scratch(planning, ".review.XXXXXX", draft->scratch) || f_path(draft->plan, F_PATH, planning, "draft.json") || f_hash(draft->plan, draft->proposed)) return f_say_failed(by);
    return plan_head_policy(draft->head.head.directory, planning, false) && find_root(draft, by) && compile(draft);
}
void draft_close(struct draft *draft) {
    if (*draft->scratch) (void)f_remove_tree(draft->scratch);
    *draft->scratch = '\0';
}
bool draft_current(const struct draft *draft) {
    char file[F_PATH], digest[65];
    return !f_path(file, sizeof(file), draft->head.planning, "draft.json") && !f_hash(file, digest) && !strcmp(digest, draft->proposed) && !plan_head_returned(draft->head.planning);
}
int plan_draft_command(int argc, char **argv) {
    const struct f_caller by = {.command = "plan"}; struct draft draft;
    if (argc != 1 || !*argv[0] || !draft_find(&draft, &by, argv[0])) return 1;
    if (!draft_open(&draft, &by)) { draft_close(&draft); return 1; }
    printf("%s\n%s\n%s\n%s\n", draft.scratch, draft.digest, draft.root, draft.plan);
    return 0;
}
