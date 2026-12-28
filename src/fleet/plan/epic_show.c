#define _POSIX_C_SOURCE 200809L
#include "fleet/plan/epic.h"
#include "fleet/support/files.h"
#include "hydra_text.h"
#include "planning_prompt.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* What the user, the control centre and the agents that plan are shown of an
 * epic. */

/* Text an agent wrote, on one line of at most limit bytes. */
void epic_line(const char *text, size_t limit) {
    char *copy = strdup(text);
    size_t length = copy ? strlen(copy) : 0;
    if (!copy) return;
    plan_clean(copy, false);
    if (length > limit) {
        for (length = limit; length && ((unsigned char)copy[length] & 0xC0U) == 0x80U; length--) {}
        copy[length] = '\0';
    }
    printf("%s%s", copy, strlen(text) > limit ? "..." : "");
    free(copy);
}

void epic_heading(json_object *part) {
    json_object *needs = f_field(part, "needs"); size_t count = json_object_array_length(needs);
    printf("Part %s, ", f_string(part, "id"));
    for (size_t i = 0; i < count; i++) printf("%s%s", i ? ", " : "after ", f_text(json_object_array_get_idx(needs, i)));
    printf("%s\n", count ? "" : "starts at once");
    if (json_object_get_boolean(f_field(part, "milestone"))) printf("Milestone: ");
    epic_line(f_string(part, "objective"), EPIC_OBJECTIVE_LIMIT);
    putchar('\n');
}
static const char *or_dash(const char *text) { return text[0] ? text : "-"; }

static const char *verdict_name(enum epic_verdict verdict) {
    static const char *const names[] = {"unmeasured", "pass", "fail"};
    return names[verdict];
}
/* For the control centre: a row for the goal's criteria as a
 * whole (how many pass, of how many, on which commit, and whether that is the
 * epic's branch as it is now), then one for each. Nothing without criteria. */
static void goal_rows(const struct epic *epic) {
    if (!epic->criteria) return;
    printf("G\t%zu\t%zu\t%s\t%s\n", epic->passing, epic->criteria, or_dash(epic->measured), epic->current ? "current" : epic->measured[0] ? "earlier" : "never");
    for (size_t i = 0; i < epic->criteria; i++) {
        const struct epic_criterion *criterion = &epic->criterion[i];
        printf("C\t%s\t%s\t%s\t%s\t", criterion->id, verdict_name(criterion->verdict), criterion->fell ? "fell" : "-", or_dash(criterion->detail));
        epic_line(criterion->text, EPIC_CRITERION_LIMIT);
        putchar('\n');
    }
}
/* The same for a person. */
static void criterion_status(const struct epic *epic, const struct epic_criterion *criterion, int width) {
    static const char *const marks[] = {"-", "pass", "FAIL"};
    printf("  %-*s  %-4s  ", width, criterion->id, marks[criterion->verdict]);
    epic_line(criterion->text, EPIC_CRITERION_LIMIT);
    if (criterion->verdict == EPIC_FAIL)
        printf(" (%s%s; %s/%s/%s.log)", criterion->detail[0] ? criterion->detail : "failed", criterion->fell ? ", and it passed before" : "", epic->records, epic->measured, criterion->id);
    putchar('\n');
}
static void goal_status(const struct epic *epic) {
    const char *noun = epic->criteria == 1 ? "criterion" : "criteria";
    int width = 0;
    if (!epic->criteria) return;
    if (!epic->measured[0]) printf("\nGoal: %zu %s, not measured yet\n", epic->criteria, noun);
    else printf("\nGoal: %zu of %zu %s pass on commit %.12s%s\n", epic->passing, epic->criteria, noun, epic->measured,
                epic->current ? ", where the epic's branch is now" : "; the epic's branch has moved on since");
    for (size_t i = 0; i < epic->criteria; i++) if ((int)strlen(epic->criterion[i].id) > width) width = (int)strlen(epic->criterion[i].id);
    for (size_t i = 0; i < epic->criteria; i++) criterion_status(epic, &epic->criterion[i], width);
}
static json_object *goal_json(const struct epic *epic) {
    json_object *goal = json_object_new_object(), *list = json_object_new_array();
    f_nullable_add(goal, "commit", epic->measured[0] ? epic->measured : NULL);
    json_object_object_add(goal, "current", json_object_new_boolean(epic->current));
    f_int_add(goal, "passing", (int64_t)epic->passing); f_int_add(goal, "total", (int64_t)epic->criteria);
    for (size_t i = 0; i < epic->criteria; i++) {
        const struct epic_criterion *criterion = &epic->criterion[i];
        json_object *row = json_object_new_object();
        f_string_add(row, "id", criterion->id); f_string_add(row, "criterion", criterion->text);
        json_object_object_add(row, "run", json_object_get(criterion->run));
        f_string_add(row, "state", verdict_name(criterion->verdict));
        f_nullable_add(row, "detail", criterion->detail[0] ? criterion->detail : NULL);
        json_object_object_add(row, "passed_before", json_object_new_boolean(criterion->fell));
        json_object_array_add(list, row);
    }
    json_object_object_add(goal, "criteria", list);
    return goal;
}

static void running_hint(const struct epic_part *part) {
    if (!part->run[0]) { printf("starting"); return; }
    if (part->stalled) { printf("no sign of life for %ld minutes; see hydra plan status %s, and go on with hydra workflow resume %s", part->quiet / 60, part->run, part->run); return; }
    if (part->host[0]) printf("on %s; ", part->host);
    printf("follow it with hydra plan status %s", part->run);
}
/* What the state means and what the user can do about it. */
/* What to do about a plan that its agent published. */
static void proposed_hint(const struct epic *epic, const struct epic_part *part) {
    if (epic->plans_left && !part->held[0]) printf("its plan starts without you when a part that runs ends; or");
    else printf("its plan waits for you%s%s:", part->held[0] ? ", because " : "", part->held);
    printf(" hydra plan show %s, then hydra plan approve %s", part->branch, part->branch);
}

/* What to do about a part before its plan runs. */
static void planning_hint(const struct epic *epic, const struct epic_part *part, const char *missing) {
    const char *alone = epic->plans_left ? ", and its plan can start without you" : " with you";
    if (part->state == EPIC_PROPOSED) { proposed_hint(epic, part); return; }
    if (part->state == EPIC_PLANNING) {
        if (epic->plans_left) printf("its agent plans it%s: hydra switch %s", alone, part->branch);
        else printf("plan it with its agent: hydra switch %s", part->branch);
        return;
    }
    if (part->state == EPIC_WAITING) printf("waits for %s", missing);
    else printf("can start");
    if (!part->planned) printf(part->state == EPIC_WAITING ? "; then an agent plans it%s" : "; an agent then plans it%s", alone);
}

/* What to do about a part that is an epic of its own; false when the usual
 * words fit. */
static bool child_hint(const struct epic_part *part) {
    const char *child = part->child;
    switch (part->state) {
        case EPIC_PROPOSED: printf("its agent made it an epic of its own, which waits for you: hydra epic show %s, then hydra epic approve %s", child, child); return true;
        case EPIC_RUNNING: printf("is the epic %s: hydra epic status %s", child, child); return true;
        case EPIC_MERGING: printf("the epic %s is done, and its branch goes onto this epic's branch next", child); return true;
        default: return false;
    }
}

/* What to do about a milestone. */
static void milestone_hint(const struct epic_part *part, const char *missing) {
    switch (part->state) {
        case EPIC_WAITING: printf("waits for %s; then an agent reviews whether the epic is on course", missing); break;
        case EPIC_READY: printf("can start: an agent reviews whether the epic is on course"); break;
        case EPIC_STOPPED: printf("its reviewing head was stopped: hydra resume %s", part->branch); break;
        case EPIC_FAILED:
            epic_line(part->problem, 700);
            printf("; then hydra epic done %s to go on as planned, or hydra epic retry %s for another review once you changed something", part->id, part->id);
            break;
        case EPIC_DONE: printf("passed"); break;
        default: printf("an agent reviews whether the epic is on course: hydra switch %s", part->branch); break;
    }
}

static void hint(const struct epic *epic, const struct epic_part *part, const char *missing) {
    const char *id = epic->id;
    if (part->milestone) { milestone_hint(part, missing); return; }
    if (part->child[0] && child_hint(part)) return;
    switch (part->state) {
        case EPIC_WAITING: case EPIC_READY: case EPIC_PLANNING: case EPIC_PROPOSED: planning_hint(epic, part, missing); break;
        case EPIC_STOPPED: printf("its planning head was stopped: hydra resume %s", part->branch); break;
        case EPIC_RUNNING: running_hint(part); break;
        case EPIC_ASKING: printf("asks you something: hydra plan status %s", part->run); break;
        case EPIC_FAILED:
            if (part->problem[0]) { epic_line(part->problem, 400); printf("; "); }
            else if (part->run[0]) printf("see hydra plan review %s; ", part->run);
            printf("then hydra epic retry %s, or hydra epic replan %s", part->id, part->id);
            break;
        case EPIC_MERGING: printf("its result goes onto the epic's branch next"); break;
        case EPIC_CONFLICT: epic_line(part->problem, 700); printf("; then hydra epic continue %s", id); break;
        case EPIC_DONE: printf("on the epic's branch"); break;
    }
}

void epic_page(const struct epic *epic, const char *state, const char *owner, const char *branch) {
    printf("E\t%s\t%s\t%zu\t%zu\t%s\t%s\t", epic->id, state, epic->done, epic->count, or_dash(owner), or_dash(branch));
    epic_line(epic->goal, EPIC_GOAL_LIMIT);
    putchar('\n');
    for (size_t i = 0; i < epic->count; i++) {
        const struct epic_part *part = &epic->part[epic->order[i]];
        json_object *needs = f_field(json_object_array_get_idx(epic->parts, epic->order[i]), "needs");
        char missing[EPIC_PARTS * (EPIC_PART_LIMIT + 1)];
        epic_missing(epic, epic->order[i], missing, sizeof(missing));
        printf("P\t%s\t%s\t%s", part->id, epic_state_name(part->state), json_object_array_length(needs) ? "" : "-");
        for (size_t j = 0; j < json_object_array_length(needs); j++) printf("%s%s", j ? "," : "", f_text(json_object_array_get_idx(needs, j)));
        /* Where it runs or ran; before that, the computer its plan asks for. */
        printf("\t%s\t%s\t%s\t%s\t", or_dash(part->branch), or_dash(part->run), or_dash(part->worker), or_dash(part->host[0] || part->run[0] ? part->host : part->wish));
        hint(epic, part, missing);
        putchar('\n');
    }
    goal_rows(epic);
}

void epic_status(const struct epic *epic) {
    int width = 0;
    printf("Epic %s: %zu of %zu part%s done\n  ", epic->id, epic->done, epic->count, epic->count == 1 ? "" : "s");
    epic_line(epic->goal, EPIC_GOAL_LIMIT);
    printf("\n\n");
    for (size_t i = 0; i < epic->count; i++) if ((int)strlen(epic->part[i].id) > width) width = (int)strlen(epic->part[i].id);
    for (size_t i = 0; i < epic->count; i++) {
        const struct epic_part *part = &epic->part[epic->order[i]];
        char missing[EPIC_PARTS * (EPIC_PART_LIMIT + 1)];
        epic_missing(epic, epic->order[i], missing, sizeof(missing));
        printf("  %-*s  %-8s  ", width, part->id, epic_state_name(part->state));
        hint(epic, part, missing);
        putchar('\n');
    }
    goal_status(epic);
}

json_object *epic_json(const struct epic *epic) {
    json_object *data, *parts;
    data = json_object_new_object(); parts = json_object_new_array();
    f_string_add(data, "id", epic->id); f_string_add(data, "goal", epic->goal);
    f_int_add(data, "done", (int64_t)epic->done); f_int_add(data, "total", (int64_t)epic->count);
    for (size_t i = 0; i < epic->count; i++) {
        const struct epic_part *part = &epic->part[epic->order[i]];
        json_object *row = json_object_new_object();
        f_string_add(row, "id", part->id); f_string_add(row, "objective", part->objective);
        f_string_add(row, "state", epic_state_name(part->state));
        json_object_object_add(row, "needs", json_object_get(f_field(json_object_array_get_idx(epic->parts, epic->order[i]), "needs")));
        json_object_object_add(row, "planned", json_object_new_boolean(part->planned));
        if (part->milestone) json_object_object_add(row, "milestone", json_object_new_boolean(true));
        if (part->child[0]) f_string_add(row, "epic", part->child);
        f_nullable_add(row, "head", part->branch[0] ? part->branch : NULL);
        f_nullable_add(row, "run", part->run[0] ? part->run : NULL);
        f_nullable_add(row, "host", part->host[0] ? part->host : NULL);
        f_nullable_add(row, "problem", part->problem[0] ? part->problem : NULL);
        json_object_array_add(parts, row);
    }
    json_object_object_add(data, "parts", parts);
    if (epic->criteria) json_object_object_add(data, "done_when", goal_json(epic));
    return f_success("epic status", data);
}

#define PROMPT_LIMIT 60000U
/* Whether the epic is itself a part of another, and so holds no epic. */
static bool exists_parent(const char *directory) {
    char path[F_PATH];
    return f_path(path, sizeof(path), directory, "parent") || !access(path, F_OK);
}

/* What the planner of one part has to know about the others. */
static char *part_context(const struct epic *epic, size_t at) {
    const char *directory = epic->directory;
    struct hydra_text notes = {0};
    char *known, *text = NULL;
    size_t size = 0;
    FILE *out = open_memstream(&text, &size);
    if (!out) return NULL;
    fprintf(out, "%s\n\nThis is the part %s of the epic %s. The goal of the whole epic: %s\nThe other parts have plans of their own, so leave their work to them:\n",
            epic->part[at].objective, epic->part[at].id, epic->id, epic->goal);
    for (size_t i = 0; i < epic->count; i++) {
        const struct epic_part *part = &epic->part[epic->order[i]];
        if (epic->order[i] != at) fprintf(out, "- %s (%s): %.300s\n", part->id, part->state == EPIC_DONE ? "done, and in this worktree" : "not done yet", part->objective);
    }
    epic_notes_add(&notes, epic->document, directory, epic->part[at].id);
    if ((known = hydra_text_take(&notes))) fputs(known, out);
    free(known);
    if (epic->part[at].run[0]) fprintf(out, "An earlier plan of this part failed; hydra plan review %s shows why.\n", epic->part[at].run);
    fprintf(out, "Plan only this part. Its plan starts from the epic's branch, and Hydra merges the result there when the checks pass. Give the plan no id and no worker branch that another part could use.");
    if (!exists_parent(directory))
        fprintf(out, " When the part is too big for one plan, publish an epic for it in its place, from this head with hydra epic propose: hydra epic schema prints the format. "
                     "The user approves that epic, its parts start from this epic's branch, and Hydra merges its result there as the result of this part.");
    if (epic_plans_left(directory))
        fprintf(out, " The user is not here to plan with you, and allowed this plan to start without them: ask nothing and do not wait. Read the code, write the plan and publish it at once. "
                     "Hydra starts it by itself when it passes the plan policy and pushes nothing; when Hydra prints what to fix, fix it and publish again.");
    if (fclose(out)) { free(text); return NULL; }
    return text;
}

char *epic_planner_prompt(const struct epic *epic, size_t at, const char *branch, const char *profile) {
    char *objective = part_context(epic, at), *prompt = objective ? malloc(PROMPT_LIMIT) : NULL;
    if (prompt && !planning_prompt(epic->part[at].id, branch, profile, objective, epic->tree, false, prompt, PROMPT_LIMIT)) { free(prompt); prompt = NULL; }
    free(objective);
    return prompt;
}

char *epic_divider_prompt(const char *branch, const char *checkout, const char *goal) {
    char hosts[1400]; struct hydra_text text = {0};
    planning_hosts(true, hosts, sizeof(hosts));
    hydra_text_format(&text, "Branch: %s\nDivide this goal into an epic with the user: %s\n\n"
        "Hydra epic handoff: plan only; do not implement or run anything. Never commit, and never change the user's checkout at %s or any branch; write only your epic file in this worktree. "
        "An epic is a goal and its parts. Each part is one plan with one result, and needs name the parts that have to be finished before it. Parts without needs between them run at the same time, so give such parts different files. "
        "hydra epic schema prints the format of an epic, and hydra plan schema the format of the plan in a part. "
        "Read the code, discuss the parts with the user, and write the plan of as many parts as you can now. "
        "Leave the plan out of a part that cannot be planned well before the parts it needs are written, or where the user wants to stop and decide: when its turn comes, an agent plans it with the user. "
        "%sEnd with a part that needs the others and checks the whole, because the other parts are checked one by one. "
        "Give the epic done_when too: what has to hold for the goal itself, each criterion with a command that shows it. Hydra runs these commands on the epic's branch after every merge, so the user sees how far the goal is; write them so that they fail until the work is there, and agree them with the user. "
        "Publish from this head with hydra epic propose <epic.json>. Hydra checks it at once and prints what to fix: fix it and publish again. Republish when the user asks for changes. "
        "The user reviews it with hydra epic show and approves it with hydra epic approve; never approve or start an epic yourself. "
        "Run updates arrive in this conversation as lines starting with Hydra:; report them, but do not execute or modify a run. "
        "A saved epic is not approval or completed work.\n", branch, goal, checkout, hosts);
    return hydra_text_take(&text);
}
