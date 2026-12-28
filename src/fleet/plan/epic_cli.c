#define _POSIX_C_SOURCE 200809L
#include "fleet/plan/epic.h"
#include "fleet/support/files.h"
#include "hydra_text.h"
#include "planning_prompt.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The epic commands of hydra-fleet workflow-plan, which lib/epic.sh calls.
 * Each borrows argv and returns caller-owned JSON, or prints and returns NULL. */

static json_object *refused(json_object *errors) {
    json_object *result = plan_failure("epic", "invalid_epic", "the epic cannot be used; see data.diagnostics", "fix each listed problem and publish it again");
    json_object *data = json_object_new_object();
    json_object_object_add(data, "diagnostics", errors);
    json_object_object_add(result, "data", data);
    return result;
}

/* epic-read <draft> [<part>...]: the epic with every member written out. The
 * named parts have started, so the epic must keep them. */
static json_object *read_command(int argc, char **argv) {
    json_object *errors = json_object_new_array(), *draft = argc >= 2 ? plan_read(argv[1]) : NULL, *epic = NULL;
    if (!draft) plan_error(errors, "$", "invalid_json", "expected a bounded UTF-8 JSON object without duplicate members");
    else epic = epic_normal(draft, errors);
    for (int i = 2; epic && i < argc; i++) {
        char message[160];
        if (plan_index(f_field(epic, "parts"), argv[i]) >= 0) continue;
        (void)f_format(message, sizeof(message), "part %.64s has started, so the epic must keep it", argv[i]);
        plan_error(errors, "parts", "started_part", message);
    }
    json_object_put(draft);
    if (json_object_array_length(errors)) { json_object_put(epic); return refused(errors); }
    puts(json_object_to_json_string_ext(epic, JSON_C_TO_STRING_PLAIN));
    json_object_put(errors); json_object_put(epic);
    return NULL;
}

/* epic-plan <epic> <part> <attempt> [<epic-dir>]: the short plan of a part;
 * nothing when it is planned later. With the epic's records, as its agents
 * hear it: with the goal and what the other parts left. */
static json_object *plan_command(int argc, char **argv) {
    json_object *epic = argc == 4 || argc == 5 ? plan_read(argv[1]) : NULL, *plan;
    if (!epic || plan_index(f_field(epic, "parts"), argv[2]) < 0) { json_object_put(epic); return plan_failure("epic", "invalid_arguments", "the epic has no such part", "see hydra epic status"); }
    plan = epic_part_plan(epic, argv[2], strtol(argv[3], NULL, 10));
    if (plan && argc == 5) epic_brief(plan, epic, argv[4], argv[2]);
    if (plan) puts(json_object_to_json_string_ext(plan, JSON_C_TO_STRING_PLAIN));
    json_object_put(plan); json_object_put(epic);
    return NULL;
}

static json_object *unreadable(void) {
    return plan_failure("epic", "epic_not_found", "there is no such epic, or its records are damaged", "see hydra epic list");
}

/* Text an agent wrote, on one line of at most limit bytes. */
static void line_text(const char *text, size_t limit) {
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

/* epic-goal <epic>, epic-parts <epic> (one ID a line, each after those it
 * needs) and epic-heading <epic> <part>. */
static json_object *goal_command(int argc, char **argv) {
    json_object *epic = argc == 2 ? plan_read(argv[1]) : NULL;
    if (!epic) return unreadable();
    line_text(f_string(epic, "goal"), EPIC_GOAL_LIMIT);
    putchar('\n');
    json_object_put(epic);
    return NULL;
}
static json_object *parts_command(int argc, char **argv) {
    json_object *epic = argc == 2 ? plan_read(argv[1]) : NULL, *parts = f_field(epic, "parts");
    size_t order[PLAN_STEPS], count;
    if (!epic) return unreadable();
    count = plan_order(parts, order);
    for (size_t i = 0; i < count; i++) puts(f_string(json_object_array_get_idx(parts, order[i]), "id"));
    json_object_put(epic);
    return NULL;
}
static json_object *heading_command(int argc, char **argv) {
    json_object *epic = argc == 3 ? plan_read(argv[1]) : NULL, *part = plan_find(f_field(epic, "parts"), argc == 3 ? argv[2] : NULL), *needs = f_field(part, "needs");
    if (!part) { json_object_put(epic); return unreadable(); }
    printf("Part %s, ", argv[2]);
    for (size_t i = 0; i < json_object_array_length(needs); i++) printf("%s%s", i ? ", " : "after ", f_text(json_object_array_get_idx(needs, i)));
    printf("%s\n", json_object_array_length(needs) ? "" : "starts at once");
    if (json_object_get_boolean(f_field(part, "milestone"))) printf("Milestone: ");
    line_text(f_string(part, "objective"), EPIC_OBJECTIVE_LIMIT);
    putchar('\n');
    json_object_put(epic);
    return NULL;
}

static bool load(struct epic *epic, int argc, char **argv) {
    if (argc >= 5 && epic_load(epic, argv[1], argv[2], argv[3], argv[4])) return true;
    if (argc >= 5) epic_free(epic);
    return false;
}
static const char *or_dash(const char *text) { return text[0] ? text : "-"; }

static const char *verdict_name(enum epic_verdict verdict) {
    static const char *const names[] = {"unmeasured", "pass", "fail"};
    return names[verdict];
}
/* For the shell and the control centre: a row for the goal's criteria as a
 * whole (how many pass, of how many, on which commit, and whether that is the
 * epic's branch as it is now), then one for each. Nothing without criteria. */
static void goal_rows(const struct epic *epic) {
    if (!epic->criteria) return;
    printf("G\t%zu\t%zu\t%s\t%s\n", epic->passing, epic->criteria, or_dash(epic->measured), epic->current ? "current" : epic->measured[0] ? "earlier" : "never");
    for (size_t i = 0; i < epic->criteria; i++) {
        const struct epic_criterion *criterion = &epic->criterion[i];
        printf("C\t%s\t%s\t%s\t%s\t", criterion->id, verdict_name(criterion->verdict), criterion->fell ? "fell" : "-", or_dash(criterion->detail));
        line_text(criterion->text, EPIC_CRITERION_LIMIT);
        putchar('\n');
    }
}
/* The same for a person. */
static void criterion_status(const struct epic *epic, const struct epic_criterion *criterion, int width) {
    static const char *const marks[] = {"-", "pass", "FAIL"};
    printf("  %-*s  %-4s  ", width, criterion->id, marks[criterion->verdict]);
    line_text(criterion->text, EPIC_CRITERION_LIMIT);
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

/* epic-rows <project> <epic> <document> <worktree>: for the shell, one row for
 * the epic and one for each part, in an order that follows the needs. */
static json_object *rows_command(int argc, char **argv) {
    struct epic epic;
    if (!load(&epic, argc, argv)) return unreadable();
    printf("E\t%s\t%zu\t%zu\t", epic.id, epic.done, epic.count);
    line_text(epic.goal, EPIC_GOAL_LIMIT);
    putchar('\n');
    for (size_t i = 0; i < epic.count; i++) {
        const struct epic_part *part = &epic.part[epic.order[i]];
        char missing[EPIC_PARTS * (EPIC_PART_LIMIT + 1)];
        epic_missing(&epic, epic.order[i], missing, sizeof(missing));
        printf("P\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n", part->id, epic_state_name(part->state), part->planned ? "planned" : part->milestone ? "review" : part->child[0] ? "epic" : "open",
               or_dash(part->branch), or_dash(part->run), or_dash(part->worker), or_dash(missing), or_dash(part->wish), or_dash(part->host));
    }
    goal_rows(&epic);
    epic_free(&epic);
    return NULL;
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
            line_text(part->problem, 700);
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
            if (part->problem[0]) { line_text(part->problem, 400); printf("; "); }
            else if (part->run[0]) printf("see hydra plan review %s; ", part->run);
            printf("then hydra epic retry %s, or hydra epic replan %s", part->id, part->id);
            break;
        case EPIC_MERGING: printf("its result goes onto the epic's branch next"); break;
        case EPIC_CONFLICT: line_text(part->problem, 700); printf("; then hydra epic continue %s", id); break;
        case EPIC_DONE: printf("on the epic's branch"); break;
    }
}

/* epic-page <project> <epic> <document> <worktree> <state> <owner> <branch>:
 * the epic and its parts for the control centre. */
static json_object *page_command(int argc, char **argv) {
    struct epic epic;
    if (argc != 8 || !load(&epic, argc, argv)) return unreadable();
    printf("E\t%s\t%s\t%zu\t%zu\t%s\t%s\t", epic.id, argv[5], epic.done, epic.count, or_dash(argv[6]), or_dash(argv[7]));
    line_text(epic.goal, EPIC_GOAL_LIMIT);
    putchar('\n');
    for (size_t i = 0; i < epic.count; i++) {
        const struct epic_part *part = &epic.part[epic.order[i]];
        json_object *needs = f_field(json_object_array_get_idx(epic.parts, epic.order[i]), "needs");
        char missing[EPIC_PARTS * (EPIC_PART_LIMIT + 1)];
        epic_missing(&epic, epic.order[i], missing, sizeof(missing));
        printf("P\t%s\t%s\t%s", part->id, epic_state_name(part->state), json_object_array_length(needs) ? "" : "-");
        for (size_t j = 0; j < json_object_array_length(needs); j++) printf("%s%s", j ? "," : "", f_text(json_object_array_get_idx(needs, j)));
        /* Where it runs or ran; before that, the computer its plan asks for. */
        printf("\t%s\t%s\t%s\t%s\t", or_dash(part->branch), or_dash(part->run), or_dash(part->worker), or_dash(part->host[0] || part->run[0] ? part->host : part->wish));
        hint(&epic, part, missing);
        putchar('\n');
    }
    goal_rows(&epic);
    epic_free(&epic);
    return NULL;
}

/* epic-status <project> <epic> <document> <worktree> */
static json_object *status_command(int argc, char **argv) {
    struct epic epic;
    int width = 0;
    if (!load(&epic, argc, argv)) return unreadable();
    printf("Epic %s: %zu of %zu part%s done\n  ", epic.id, epic.done, epic.count, epic.count == 1 ? "" : "s");
    line_text(epic.goal, EPIC_GOAL_LIMIT);
    printf("\n\n");
    for (size_t i = 0; i < epic.count; i++) if ((int)strlen(epic.part[i].id) > width) width = (int)strlen(epic.part[i].id);
    for (size_t i = 0; i < epic.count; i++) {
        const struct epic_part *part = &epic.part[epic.order[i]];
        char missing[EPIC_PARTS * (EPIC_PART_LIMIT + 1)];
        epic_missing(&epic, epic.order[i], missing, sizeof(missing));
        printf("  %-*s  %-8s  ", width, part->id, epic_state_name(part->state));
        hint(&epic, part, missing);
        putchar('\n');
    }
    goal_status(&epic);
    epic_free(&epic);
    return NULL;
}

/* epic-json <project> <epic> <document> <worktree> */
static json_object *json_command(int argc, char **argv) {
    struct epic epic;
    json_object *data, *parts;
    if (!load(&epic, argc, argv)) return unreadable();
    data = json_object_new_object(); parts = json_object_new_array();
    f_string_add(data, "id", epic.id); f_string_add(data, "goal", epic.goal);
    f_int_add(data, "done", (int64_t)epic.done); f_int_add(data, "total", (int64_t)epic.count);
    for (size_t i = 0; i < epic.count; i++) {
        const struct epic_part *part = &epic.part[epic.order[i]];
        json_object *row = json_object_new_object();
        f_string_add(row, "id", part->id); f_string_add(row, "objective", part->objective);
        f_string_add(row, "state", epic_state_name(part->state));
        json_object_object_add(row, "needs", json_object_get(f_field(json_object_array_get_idx(epic.parts, epic.order[i]), "needs")));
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
    if (epic.criteria) json_object_object_add(data, "done_when", goal_json(&epic));
    epic_free(&epic);
    return f_success("epic status", data);
}

#define PROMPT_LIMIT 60000U
/* Whether the epic is itself a part of another, and so holds no epic. */
static bool exists_parent(const char *directory) {
    char path[F_PATH];
    return f_path(path, sizeof(path), directory, "parent") || !access(path, F_OK);
}

/* What the planner of one part has to know about the others. */
static char *part_context(const struct epic *epic, size_t at, const char *directory) {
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

/* epic-prompt <project> <epic> <document> <worktree> <part> <branch> <profile>:
 * the first instruction of the agent that plans a part. */
static json_object *prompt_command(int argc, char **argv) {
    struct epic epic;
    char *objective, *prompt = malloc(PROMPT_LIMIT), directory[F_PATH];
    int at;
    bool made = false;
    if (argc != 8 || !prompt || !load(&epic, argc, argv)) { free(prompt); return unreadable(); }
    if ((at = plan_index(epic.parts, argv[5])) >= 0 && !f_format(directory, sizeof(directory), "%s/epics/%s", argv[1], argv[2]) &&
        (objective = part_context(&epic, (size_t)at, directory))) {
        made = planning_prompt(argv[5], argv[6], argv[7], objective, argv[4], false, prompt, PROMPT_LIMIT);
        free(objective);
    }
    if (made) puts(prompt);
    free(prompt); epic_free(&epic);
    return made ? NULL : unreadable();
}

/* epic-new-prompt <branch> <checkout> <goal>: the first instruction of the
 * agent that divides a goal into an epic. */
static json_object *new_prompt_command(int argc, char **argv) {
    char hosts[1400];
    if (argc != 4) return plan_failure("epic", "invalid_arguments", "use epic-new-prompt <branch> <checkout> <goal>", "run hydra epic --help");
    planning_hosts(true, hosts, sizeof(hosts));
    printf("Branch: %s\nDivide this goal into an epic with the user: %s\n\n"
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
        "A saved epic is not approval or completed work.\n", argv[1], argv[3], argv[2], hosts);
    return NULL;
}

json_object *epic_cli(int argc, char **argv) {
    static const struct { const char *name; json_object *(*call)(int argc, char **argv); } commands[] = {
        {"epic-read", read_command}, {"epic-plan", plan_command}, {"epic-rows", rows_command}, {"epic-status", status_command},
        {"epic-json", json_command}, {"epic-page", page_command}, {"epic-goal", goal_command}, {"epic-parts", parts_command}, {"epic-heading", heading_command},
        {"epic-prompt", prompt_command}, {"epic-new-prompt", new_prompt_command},
    };
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++)
        if (!strcmp(argv[0], commands[i].name)) return commands[i].call(argc, argv);
    if (!strcmp(argv[0], "epic-recover")) return epic_recover_cli(argc, argv);
    if (!strcmp(argv[0], "epic-kind") || !strcmp(argv[0], "epic-review-prompt") || !strcmp(argv[0], "epic-steer")) return epic_steer_cli(argc, argv);
    if (!strcmp(argv[0], "epic-alone") || !strcmp(argv[0], "epic-alone-took")) return epic_envelope_cli(argc, argv);
    if (!strcmp(argv[0], "epic-brief") || !strcmp(argv[0], "epic-handoff") || !strcmp(argv[0], "epic-decide") || !strcmp(argv[0], "epic-notes")) return epic_notes_cli(argc, argv);
    if (!strcmp(argv[0], "epic-criteria") || !strcmp(argv[0], "epic-tools") || !strcmp(argv[0], "epic-measure")) return epic_goal_cli(argc, argv);
    if (!strncmp(argv[0], "epic-standing-", 14)) return epic_standing_cli(argc, argv);
    return plan_failure("epic", "invalid_arguments", "unknown epic command", "run hydra epic --help");
}
