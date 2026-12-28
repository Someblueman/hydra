#define _XOPEN_SOURCE 700
#include "fleet/epics/epics.h"
#include "fleet/launch/launch.h"
#include "fleet/planning/planning.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* --- new: an agent divides a goal into parts with the user --- */

#define NAME_LIMIT 24U
/* "epic-" and the start of the goal, as a branch can have it. */
static void name_from(const char *goal, char branch[64]) {
    size_t used = 0; char name[NAME_LIMIT + 1] = "";
    for (; *goal && used < NAME_LIMIT; goal++) {
        const char letter = (char)tolower((unsigned char)*goal); const bool plain = (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9');
        if (plain) name[used++] = letter;
        else if (used && name[used - 1] != '-') name[used++] = '-';
    }
    while (used && name[used - 1] == '-') used--;
    name[used] = '\0';
    (void)f_format(branch, 64, "epic-%s", name);
}
int epic_new(struct f_caller *by, int argc, char **argv) {
    const char *goal = "", *profile = "", *branch = ""; char named[64], root[F_PATH], *prompt; int status = 1;
    const struct f_option options[] = {{.name = "--profile", .text = &profile}, {.name = "--branch", .text = &branch}, {.name = NULL}};
    if (!epic_words(by, &(struct epic_words){options, &goal, 1, "give the goal as one argument, in quotes"}, argc, argv)) return 1;
    if (!*goal) return epic_misused(by, "new needs a goal") ? 0 : 1;
    if (!f_caller_project(by) || !epic_checkout(by, root)) return 1;
    if (!*branch) { name_from(goal, named); branch = named; }
    if ((prompt = epic_divider_prompt(branch, root, goal))) status = epic_spawn(&(struct epic_spawn){.branch = branch, .profile = profile, .prompt = prompt});
    free(prompt);
    return status;
}

/* --- propose --- */

struct proposal {
    struct epic_ref ref; json_object *epic;
    struct plan_head owner; bool owned;  /* the head that proposes it */
    struct epic_outer outer; bool inner; /* it takes the place of a part */
    char scratch[F_PATH];
};
static bool find_owner(struct proposal *proposal, const char *branch) {
    char *git[] = {(char *)"git", (char *)"symbolic-ref", (char *)"--quiet", (char *)"--short", (char *)"HEAD", NULL}, *current;
    if (*branch) return (proposal->owned = plan_head_load(&proposal->owner, branch));
    if ((current = f_answer_line(git)) && *current) proposal->owned = plan_head_find(&proposal->owner, current);
    free(current);
    return true;
}
static bool not_published(const char *what, json_object *refused) {
    if (!refused) return false;
    fprintf(stderr, "%s\n", what);
    plan_diagnostics_print(refused, stderr);
    json_object_put(refused);
    return true;
}
/* Whether the head that plans a part of an epic may publish this epic in the
 * part's place. */
static bool may_take_part(const struct proposal *proposal) {
    const struct epic_ref *ref = &proposal->ref; const struct f_caller *by = &ref->by; const struct epic_outer *outer = &proposal->outer; struct epic_ref whole, child; struct epic_outer mine, above; char own[F_PATH], had[128], next[400];
    if (!strcmp(ref->id, outer->id)) return f_say_no(by, "epic_exists", "give the epic for the part another id", "the epic %s is the one this part belongs to", outer->id);
    if (!epic_ref_to(&whole, by, outer->id) || f_format(own, sizeof(own), "%s/parts/%s", whole.directory, outer->part)) return f_say_failed(by);
    if (epic_outer(&whole, &above)) {
        if (f_format(next, sizeof(next), "publish a plan for the part %s with hydra plan propose", outer->part)) *next = '\0';
        return f_say_no(by, "too_deep", next, "the epic %s is itself a part of the epic %s, and an epic inside another holds none", outer->id, above.id);
    }
    if (epic_has(ref, "draft.json") && (!epic_outer(ref, &mine) || strcmp(mine.id, outer->id) || strcmp(mine.part, outer->part)))
        return f_say_no(by, "epic_exists", "give the epic for the part another id", "an epic named %s exists already", ref->id);
    f_record_copy(own, "child", had, sizeof(had));
    if (!*had || !strcmp(had, ref->id) || !epic_ref_to(&child, by, had) || !epic_has(&child, "draft.json") || epic_has(&child, "removed")) return true;
    if (f_format(next, sizeof(next), "publish it again under the id %s, or ask the user to remove it with hydra epic remove %s", had, had)) *next = '\0';
    return f_say_no(by, "part_has_epic", next, "the part %s of the epic %s is the epic %s already", outer->part, outer->id, had);
}
static bool of_another_head(const struct epic_ref *ref) {
    const char *head = getenv("HYDRA_HEAD_ID"); char owner[64];
    f_record_copy(ref->directory, "owner", owner, sizeof(owner));
    return head && *head && epic_has(ref, "draft.json") && strcmp(owner, head);
}
/* Whether it may be published under its name. */
static bool may_publish(struct proposal *proposal) {
    const struct epic_ref *ref = &proposal->ref; const struct f_caller *by = &ref->by; struct epic_outer other; char *line = proposal->owned ? plan_head_epic(proposal->owner.head.directory) : NULL, *tab = line ? strchr(line, '\t') : NULL;
    if (tab) { *tab = '\0'; proposal->inner = !f_copy(proposal->outer.id, sizeof(proposal->outer.id), line) && !f_copy(proposal->outer.part, sizeof(proposal->outer.part), tab + 1); }
    free(line);
    if (epic_has(ref, "landed") || epic_has(ref, "removed")) return f_say_no(by, "epic_closed", "give the new one another id", "an epic named %s was landed or removed before", ref->id);
    if (of_another_head(ref)) return f_say_no(by, "not_owner", "give yours another id", "the epic %s was proposed by another head", ref->id);
    if (proposal->inner) return may_take_part(proposal);
    if (epic_outer(ref, &other)) return f_say_no(by, "not_owner", "give yours another id", "the epic %s is a part of the epic %s", ref->id, other.id);
    return true;
}
/* Parts that started stay part of the epic. */
static bool keeps_started(const struct proposal *proposal) {
    char parts[F_PATH]; struct f_names started; bool kept;
    if (f_path(parts, sizeof(parts), proposal->ref.directory, "parts") || !f_names_load(&started, parts, "")) return f_say_failed(&proposal->ref.by);
    kept = !not_published("The epic was not published:", epic_dropped(proposal->epic, started.names, started.count));
    f_names_free(&started);
    return kept;
}
static bool saved(const struct proposal *proposal) {
    const struct epic_ref *ref = &proposal->ref; char profile[65], value[sizeof(struct epic_outer) + 2], part[F_PATH];
    if (f_mkdirs(ref->directory) || !f_record_put(ref->directory, "draft.json", json_object_to_json_string_ext(proposal->epic, JSON_C_TO_STRING_PLAIN))) return false;
    if (proposal->owned) {
        plan_head_profile(proposal->owner.head.directory, profile);
        if (!f_record_put(ref->directory, "owner", proposal->owner.head.id) || !f_record_put(ref->directory, "profile", profile)) return false;
    }
    if (!proposal->inner) return true;
    return !f_format(value, sizeof(value), "%s\t%s", proposal->outer.id, proposal->outer.part) && !f_format(part, sizeof(part), "%s/epics/%s/parts/%s", ref->by.records, proposal->outer.id, proposal->outer.part) &&
        !f_mkdirs(part) && f_record_put(ref->directory, "parent", value) && f_record_put(part, "child", ref->id);
}

/* --- against the project's plan policy --- */

static bool plan_passes(const struct proposal *proposal, const char *part, const char *file, const char *policy) {
    json_object *plan = epic_part_plan(proposal->epic, part, 1), *answer; bool passes;
    if (!plan) return true;
    passes = f_record_put(proposal->scratch, "plan.json", json_object_to_json_string_ext(plan, JSON_C_TO_STRING_PLAIN));
    json_object_put(plan);
    if (!passes) return f_say_failed(&proposal->ref.by);
    answer = plan_check_cli(3, (char *[]){(char *)"check", (char *)file, (char *)policy, NULL});
    if (!(passes = json_object_get_boolean(f_field(answer, "ok")))) {
        printf("The plan of %s does not pass the project's plan policy:\n", part);
        plan_diagnostics_print(answer, stdout);
    }
    json_object_put(answer);
    return passes;
}
static bool passes_policy(const struct proposal *proposal) {
    char file[F_PATH], policy[F_PATH]; json_object *parts = f_field(proposal->epic, "parts"), *rules, *refused; size_t order[PLAN_STEPS], count = plan_order(parts, order); bool passes = true;
    if (f_path(file, sizeof(file), proposal->scratch, "plan.json") || f_path(policy, sizeof(policy), proposal->scratch, "policy.json")) return false;
    for (size_t i = 0; i < count; i++) if (!plan_passes(proposal, f_string(json_object_array_get_idx(parts, order[i]), "id"), file, policy)) passes = false;
    rules = plan_read(policy); refused = epic_criteria_refused(proposal->epic, rules);
    json_object_put(rules);
    if (!refused) return passes;
    puts("The criteria of the goal do not pass the project's plan policy:");
    plan_diagnostics_print(refused, stdout);
    json_object_put(refused);
    return false;
}
static void say_where_it_goes(const struct proposal *proposal) {
    const struct epic_outer *outer = &proposal->outer; const char *id = proposal->ref.id; struct epic_ref whole;
    printf("It stands for the part %s of the epic %s: its parts start from that epic's branch, and its result goes there when they are done.\n", outer->part, outer->id);
    if (epic_ref_to(&whole, &proposal->ref.by, outer->id))
        epic_tell_owner(&whole, "Hydra: in the epic %s, the agent that plans the part %s made it an epic of its own, %s. The user reviews it with hydra epic show %s and approves it with hydra epic approve %s. Tell the user; do not approve it yourself.", outer->id, outer->part, id, id, id);
}
static int publish(struct proposal *proposal) {
    const char *id = proposal->ref.id;
    if (!may_publish(proposal) || !keeps_started(proposal)) return 1;
    if (!saved(proposal)) return f_say_failed(&proposal->ref.by) ? 0 : 1;
    if (!epic_policy(&proposal->ref, proposal->scratch)) return 1;
    if (!passes_policy(proposal)) {
        printf("Epic %s saved, but it cannot be approved as it is. Fix it and publish it again. Nothing has run.\n", id);
        return PROPOSE_FAILS_POLICY;
    }
    printf("Epic %s saved; its plans pass the project's plan policy. The user reviews it with hydra epic show and approves it with hydra epic approve. Nothing has run.\n", id);
    if (proposal->inner) say_where_it_goes(proposal);
    return 0;
}
int epic_propose(struct f_caller *by, int argc, char **argv) {
    const char *file = "", *branch = ""; const struct f_option options[] = {{.name = "--branch", .text = &branch}, {.name = NULL}}; struct proposal proposal = {.ref = {.by = *by}}; json_object *refused = NULL; char epics[F_PATH]; int status = 1;
    if (!epic_words(by, &(struct epic_words){options, &file, 1, "propose takes one file"}, argc, argv)) return 1;
    if (!*file) return epic_misused(by, "propose needs a file") ? 0 : 1;
    if (!f_caller_project(by) || !find_owner(&proposal, branch)) return 1;
    proposal.epic = epic_draft(file, &refused);
    if (not_published("The epic was not published:", refused)) return 1;
    if (epic_ref_to(&proposal.ref, by, f_string(proposal.epic, "id")) && !f_path(epics, sizeof(epics), by->records, "epics") && plan_scratch(epics, ".propose.XXXXXX", proposal.scratch)) {
        status = publish(&proposal);
        (void)f_remove_tree(proposal.scratch);
    }
    json_object_put(proposal.epic);
    return status;
}
