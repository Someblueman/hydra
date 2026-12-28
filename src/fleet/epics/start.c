#define _XOPEN_SOURCE 700
#include "fleet/epics/epics.h"
#include "fleet/away/away.h"
#include "fleet/head/head.h"
#include "fleet/planning/planning.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PARALLEL 2

bool epic_run_fresh(struct epic_run *run) {
    if (!run->stale) return true;
    epic_free(&run->epic);
    if (!epic_load(&run->epic, run->ref->by.records, run->ref->id, "approved.json", run->tree)) return false;
    run->stale = false;
    return true;
}
static bool part_records(const struct epic_run *run, const char *part, char own[F_PATH]) { return !f_format(own, F_PATH, "%s/parts/%s", run->ref->directory, part) && !f_mkdirs(own); }

/* --- room on the computers --- */

/* How many more parts may run on that computer, "" for this one. The user's
 * limit holds for each. */
static int64_t slots(const struct epic_run *run, const char *host) {
    int64_t left = f_record_number(run->ref->directory, "parallel");
    if (!left) left = PARALLEL;
    for (size_t i = 0; i < run->epic.count; i++) left -= epic_part_running(&run->epic.part[i]) && !strcmp(run->epic.part[i].host, host);
    return left;
}
static int full_hosts(const struct epic_run *run, char *full[EPIC_PARTS]) {
    int count = 0;
    for (size_t i = 0; i < run->epic.count; i++) {
        char *host = (char *)run->epic.part[i].host;
        if (*host && slots(run, host) <= 0) full[count++] = host;
    }
    return count;
}
/* A part for any computer goes to a free one with a slot left, and stays here
 * only when there is none. */
static void choose(const struct epic_run *run, const char *compiled, char host[EPIC_TEXT]) {
    char runs[F_PATH], *full[EPIC_PARTS], *place = NULL; json_object *plan = plan_read(compiled), *refused = NULL; bool chosen;
    struct away_wish wish = {.compiled = plan, .host = AWAY_ANY, .source = run->tree, .runs = runs, .without = full, .count = full_hosts(run, full)};
    chosen = plan && !f_path(runs, sizeof(runs), run->ref->by.records, "workflows/runs") && !(refused = away_choose(&wish, &place)) && place;
    if (chosen) place[strcspn(place, "\t\n")] = '\0';
    if (!chosen || f_copy(host, EPIC_TEXT, place)) (void)f_copy(host, EPIC_TEXT, "local");
    free(place); json_object_put(refused); json_object_put(plan);
}

/* --- a part's own plan --- */

bool epic_compile(const struct epic_plan *plan, const char *scratch, char digest[65], json_object **answer) {
    json_object *text = epic_part_plan(plan->epic, plan->part, plan->attempt); char file[F_PATH], compiled[F_PATH]; const char *found; bool good;
    *answer = NULL;
    if (text && plan->records) epic_brief(text, plan->epic, plan->records, plan->part);
    good = text && f_record_put(scratch, "plan.json", json_object_to_json_string_ext(text, JSON_C_TO_STRING_PLAIN)) && !f_path(file, sizeof(file), scratch, "plan.json") && !f_path(compiled, sizeof(compiled), scratch, "compiled.json") && !chdir(plan->root);
    json_object_put(text);
    if (!good) return false;
    (void)unlink(compiled);
    *answer = plan_compile_files(file, plan->policy, plan->root, compiled, NULL);
    found = f_string(f_field(*answer, "data"), "sha256");
    return json_object_get_boolean(f_field(*answer, "ok")) && found && !f_copy(digest, 65, found);
}
/* What an owner of a launch is told: the part and the computer, or NULL for a
 * plan that its own agent wrote. */
struct beginning { const struct launch_wish *wish; const char *part, *host; };
static int begin(void *context) {
    const struct beginning *beginning = context; char run[64];
    if (beginning->part && (setenv("HYDRA_EPIC_PART", beginning->part, 1) || setenv("HYDRA_PLAN_HOST", beginning->host, 1))) return 1;
    return launch_begin(beginning->wish, run) ? 0 : 1;
}
/* Runs belong to the conversation that proposed the epic while it is there. */
static bool owner_of(const struct epic_ref *ref, char owner[64], char instance[64]) {
    char head[F_PATH];
    f_record_copy(ref->directory, "owner", owner, 64);
    if (!*owner || f_format(head, sizeof(head), "%s/heads/%s", ref->by.records, owner)) return false;
    f_record_copy(head, "current-instance", instance, 64);
    return *instance != '\0';
}
static void launch_compiled(struct epic_run *run, const char *part, const char *own, const char *scratch, const char *digest, const char *host) {
    char compiled[F_PATH], log[F_PATH], value[EPIC_TEXT * 2], owner[64], instance[64], *why; const bool owned = owner_of(run->ref, owner, instance);
    struct launch_wish wish = {.digest = digest, .compiled = compiled, .root = run->tree, .head = owned ? owner : NULL, .instance = owned ? instance : NULL};
    if (f_path(compiled, sizeof(compiled), scratch, "compiled.json") || f_path(log, sizeof(log), scratch, "launch.log") || f_format(value, sizeof(value), "%s\t%s", run->ref->id, part) || !f_record_put(own, "launch", digest)) return;
    run->stale = true;
    if (!epic_apart(log, begin, &(struct beginning){&wish, value, host})) {
        if (!strcmp(host, "local")) printf("Started %s.\n", part); else printf("Started %s on %s.\n", part, host);
        return;
    }
    if ((why = epic_error_text(log))) epic_problem(own, "%s", why);
    free(why);
}
/* Starts it from the epic's branch as it is now, unless its computer has no
 * room for it. */
static void launch(struct epic_run *run, size_t at, const char *own, const char *scratch) {
    const struct epic_part *part = &run->epic.part[at]; char policy[F_PATH], digest[65], host[EPIC_TEXT] = "local", *why; json_object *answer; const int64_t tries = f_record_number(own, "attempt"), here = slots(run, "");
    if (f_path(policy, sizeof(policy), run->ref->directory, "policy.json")) return;
    if (!epic_compile(&(struct epic_plan){run->epic.document, part->id, policy, run->tree, run->ref->directory, tries ? tries : 1}, scratch, digest, &answer)) {
        why = answer ? epic_diagnostics(answer) : NULL;
        epic_problem(own, "its plan cannot start: %s", why ? why : "its files could not be written");
        run->stale = true;
        free(why); json_object_put(answer);
        return;
    }
    json_object_put(answer);
    if (!strcmp(part->wish, AWAY_ANY)) {
        char compiled[F_PATH];
        if (!f_path(compiled, sizeof(compiled), scratch, "compiled.json")) choose(run, compiled, host);
    } else if (*part->wish && f_copy(host, sizeof(host), part->wish)) return;
    if (strcmp(host, "local") || here > 0) launch_compiled(run, part->id, own, scratch, digest, host);
}
static void start_plan(struct epic_run *run, size_t at) {
    const struct epic_part *part = &run->epic.part[at]; char own[F_PATH], scratch[F_PATH];
    if (strcmp(part->wish, AWAY_ANY) && slots(run, part->wish) <= 0) return;
    if (!part_records(run, part->id, own) || !plan_scratch(run->ref->directory, ".launch.XXXXXX", scratch)) return;
    launch(run, at, own, scratch);
    (void)f_remove_tree(scratch);
}

/* --- an agent that plans or reviews --- */

/* An unused branch, <epic>-<part>-<kind>. */
static bool free_branch(const struct epic_run *run, const char *part, const char *kind, char branch[512]) {
    struct f_head head;
    if (f_format(branch, 512, "%s-%s-%s", run->ref->id, part, kind)) return false;
    for (int try = 2; f_head_of_branch(branch, &head) || branch_there(branch, false); try++)
        if (f_format(branch, 512, "%s-%s-%s-%d", run->ref->id, part, kind, try)) return false;
    return true;
}
struct agent { const char *part, *own, *kind; char branch[512], profile[65]; };
static bool prompt_written(const struct epic_run *run, size_t at, const struct agent *agent, const char *file) {
    char *prompt = run->epic.part[at].milestone ? epic_reviewer_prompt(&run->epic, at) : epic_planner_prompt(&run->epic, at, agent->branch, agent->profile);
    bool written = prompt && !f_write(file, prompt, strlen(prompt), true);
    free(prompt);
    return written;
}
/* Notes which head it is, and at a head that plans, for which part. */
static bool noted(const struct epic_run *run, const struct agent *agent, bool plans) {
    struct f_head head; char value[EPIC_TEXT * 2];
    return f_head_of_branch(agent->branch, &head) && !f_format(value, sizeof(value), "%s\t%s", run->ref->id, agent->part) &&
        (!plans || f_record_put(head.directory, "epic", value)) && f_record_put(agent->own, "head", head.id);
}
static bool agent_starts(const struct epic_run *run, size_t at, const struct agent *agent, const char *scratch) {
    char prompt[F_PATH], log[F_PATH], *why; const bool plans = !run->epic.part[at].milestone;
    struct epic_spawn spawn = {.directory = run->tree, .branch = agent->branch, .profile = agent->profile, .prompt_file = prompt};
    if (f_path(prompt, sizeof(prompt), scratch, "prompt") || f_path(log, sizeof(log), scratch, "log")) return false;
    if (prompt_written(run, at, agent, prompt) && !epic_apart(log, epic_spawn, &spawn) && noted(run, agent, plans)) return true;
    why = epic_error_text(log);
    epic_problem(agent->own, "its %s agent did not start: %s", plans ? "planning" : "reviewing", why ? why : "");
    free(why);
    return false;
}
static void start_agent(struct epic_run *run, size_t at) {
    const struct epic_part *part = &run->epic.part[at]; const struct epic_ref *ref = run->ref; char own[F_PATH], scratch[F_PATH]; bool started;
    struct agent agent = {.part = part->id, .own = own, .kind = part->milestone ? "review" : "plan"};
    if (!part_records(run, part->id, own) || !free_branch(run, part->id, agent.kind, agent.branch) || !plan_scratch(ref->directory, ".agent.XXXXXX", scratch)) return;
    f_record_copy(ref->directory, "profile", agent.profile, sizeof(agent.profile));
    run->stale = true;
    started = agent_starts(run, at, &agent, scratch);
    (void)f_remove_tree(scratch);
    if (!started) return;
    if (part->milestone) {
        printf("An agent now reviews the epic at the milestone %s: hydra switch %s\n", part->id, agent.branch);
        epic_tell_owner(ref, "Hydra: the epic %s reached its milestone %s, and the agent in %s reviews whether it is on course. Tell the user.", ref->id, part->id, agent.branch);
        return;
    }
    epic_forget(own, "launch"); epic_forget(own, "problem");
    printf("An agent now plans %s with you: hydra switch %s\n", part->id, agent.branch);
}
void epic_start_ready(struct epic_run *run, size_t at) { if (run->epic.part[at].planned) start_plan(run, at); else start_agent(run, at); }

/* --- a plan that its agent published --- */

/* Whether it passes the policy the user approved the epic with, whatever the
 * project's is now. */
static bool within(const struct epic_ref *ref, const struct draft *draft) {
    char policy[F_PATH], assets[F_PATH], out[F_PATH]; json_object *answer; bool good;
    if (f_path(policy, sizeof(policy), ref->directory, "policy.json") || f_path(assets, sizeof(assets), draft->head.planning, "assets") || f_path(out, sizeof(out), draft->scratch, "within.json") || chdir(draft->root)) return false;
    answer = plan_compile_files(draft->plan, policy, draft->root, out, assets);
    good = json_object_get_boolean(f_field(answer, "ok"));
    json_object_put(answer);
    return good;
}
static bool room_for(const struct epic_run *run, const char *file) {
    json_object *plan = plan_read(file); const char *host = away_host(plan); const bool room = host && !strcmp(host, AWAY_ANY) ? true : slots(run, host ? host : "") > 0;
    json_object_put(plan);
    return room;
}
static void start_alone(struct epic_run *run, const char *part, const struct draft *draft, const char *copy) {
    const struct epic_ref *ref = run->ref; char log[F_PATH], digest[65];
    const struct launch_wish wish = {.digest = draft->digest, .compiled = draft->compiled, .root = draft->root, .head = draft->head.head.id, .instance = draft->head.instance};
    /* What was checked is what starts, whatever was published meanwhile. */
    if (!room_for(run, copy) || f_hash(copy, digest) || strcmp(digest, draft->proposed) || !draft_current(draft) || f_path(log, sizeof(log), draft->scratch, "launch.log")) return;
    run->stale = true;
    if (epic_apart(log, begin, &(struct beginning){.wish = &wish}) || !epic_alone_took(ref->directory, part, copy)) return;
    printf("Started the plan %s wrote for %s, as you allowed.\n", draft->branch, part);
    epic_tell_owner(ref, "Hydra: in the epic %s, the plan that %s wrote for the part %s started without the user, as the user allowed. Tell the user.", ref->id, draft->branch, part);
}
static void look_at(struct epic_run *run, const char *part, struct draft *draft, const char *copy) {
    const struct f_caller quiet = {.command = "epic", .quiet = true}; const struct epic_ref *ref = run->ref; const char *why = NULL; const bool passes = draft_open(draft, &quiet) && within(ref, draft);
    enum epic_alone alone = epic_alone(ref->directory, part, copy, passes, &why);
    if (alone == EPIC_ALONE_STARTS) start_alone(run, part, draft, copy);
    if (alone != EPIC_ALONE_HELD) return;
    printf("The plan %s wrote for %s waits for you, because %s.\n", draft->branch, part, why);
    epic_tell_owner(ref, "Hydra: in the epic %s, the plan that %s wrote for the part %s waits for the user, because %s. The user reviews it with hydra plan show %s. Tell the user; do not approve it yourself.",
        ref->id, draft->branch, part, why, draft->branch);
}
static bool copied(const char *planning, const char *scratch, char copy[F_PATH]) {
    char from[F_PATH], *text = f_path(from, sizeof(from), planning, "draft.json") ? NULL : f_read(from, F_LIMIT); bool done;
    done = text && !f_path(copy, F_PATH, scratch, "draft.json") && !f_write(copy, text, strlen(text), true);
    free(text);
    return done;
}
void epic_start_proposed(struct epic_run *run, size_t at) {
    const struct epic_part *part = &run->epic.part[at]; struct draft draft = {0}; char scratch[F_PATH], copy[F_PATH], id[EPIC_TEXT];
    if (!epic_has(run->ref, "plans") || !plan_head_find(&draft.head, part->branch) || f_copy(draft.branch, sizeof(draft.branch), part->branch) || f_copy(id, sizeof(id), part->id)) return;
    if (!plan_scratch(draft.head.planning, ".alone.XXXXXX", scratch)) return;
    if (copied(draft.head.planning, scratch, copy)) look_at(run, id, &draft, copy);
    draft_close(&draft);
    (void)f_remove_tree(scratch);
}
