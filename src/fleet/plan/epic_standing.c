#define _POSIX_C_SOURCE 200809L
#include "fleet/plan/epic.h"
#include "fleet/support/files.h"
#include "fleet/support/sha256.h"
#include "fleet/task/task.h"
#include "hydra_text.h"
#include <stdlib.h>
#include <string.h>

/* A standing goal (hydra goal): something that has to stay true of the
 * project, with criteria that carry commands as the goal of an epic has them.
 * Hydra measures them on a timer on the user's checkout, and an agent starts
 * when one fails. The file kept is {"goal", "done_when"}; a measurement is a
 * directory with one file for each criterion, "pass" or "fail<TAB>why". */

#define STANDING_GOAL 2000

static json_object *unreadable(void) {
    return plan_failure("goal", "goal_not_found", "there is no such goal, or its records are damaged", "see hydra goal list");
}

/* epic-standing-read <file>: the goal as it is kept, or what is wrong. */
static json_object *read_command(int argc, char **argv) {
    static const char *const keys[] = {"goal", "done_when", NULL};
    json_object *draft = argc == 2 ? plan_read(argv[1]) : NULL, *errors = json_object_new_array(), *out = json_object_new_object(), *result, *data;
    const char *goal = f_string(draft, "goal");
    if (!draft || !json_object_is_type(draft, json_type_object) || !task_keys(draft, keys)) {
        plan_error(errors, "$", "invalid_goal", "a goal is a JSON object with goal, what has to stay true, and done_when, the criteria that show it");
    } else {
        if (!goal || !goal[0] || strlen(goal) > STANDING_GOAL) plan_error(errors, "goal", "invalid_goal", "goal must be text of 1 to 2000 bytes");
        else f_string_add(out, "goal", goal);
        if (!f_field(draft, "done_when")) plan_error(errors, "done_when", "invalid_criterion", "done_when lists 1 to 32 criteria, each with id, criterion and run; a goal without them cannot be measured");
        else epic_criteria_normal(draft, out, errors);
    }
    json_object_put(draft);
    if (!json_object_array_length(errors)) {
        puts(json_object_to_json_string_ext(out, JSON_C_TO_STRING_PLAIN));
        json_object_put(errors); json_object_put(out);
        return NULL;
    }
    json_object_put(out);
    result = plan_failure("goal", "invalid_goal", "the goal cannot be used; see data.diagnostics", "fix each listed problem and add it again");
    data = json_object_new_object();
    json_object_object_add(data, "diagnostics", errors);
    json_object_object_add(result, "data", data);
    return result;
}

/* What the measurement in records says of a criterion: "pass", "fail" with
 * why in detail, or "open" when it was not measured. */
static const char *verdict(const char *records, const char *id, char *detail, size_t size) {
    char path[F_PATH], *text = records[0] && !f_path(path, sizeof(path), records, id) ? f_read(path, 4096) : NULL;
    const char *state = "open";
    detail[0] = '\0';
    if (text) {
        text[strcspn(text, "\r\n")] = '\0';
        if (!strcmp(text, "pass")) state = "pass";
        else if (!strncmp(text, "fail", 4)) {
            state = "fail";
            if (text[4] == '\t' && f_copy(detail, size, text + 5)) detail[0] = '\0';
        }
    }
    free(text);
    return state;
}

struct standing {
    json_object *document, *list;
    const char *goal;
    size_t count;
};
static bool standing_open(struct standing *goal, const char *file) {
    goal->document = plan_read(file);
    goal->list = f_field(goal->document, "done_when");
    goal->goal = f_string(goal->document, "goal");
    if (!goal->goal || !plan_list(goal->list, 1, EPIC_CRITERIA)) { json_object_put(goal->document); return false; }
    goal->count = json_object_array_length(goal->list);
    return true;
}

/* epic-standing-rows <goal.json> <records|"">: a row "G" with the goal, then
 * one row for each criterion: state, id, why it fails, what has to hold. */
static json_object *rows_command(int argc, char **argv) {
    struct standing goal;
    char *said;
    if (argc != 3 || !standing_open(&goal, argv[1])) return unreadable();
    if ((said = strdup(goal.goal))) { plan_clean(said, false); printf("G\t%s\n", said); }
    free(said);
    for (size_t i = 0; i < goal.count; i++) {
        json_object *item = json_object_array_get_idx(goal.list, i);
        char detail[EPIC_TEXT], *text = strdup(f_string(item, "criterion") ? f_string(item, "criterion") : "");
        const char *state = verdict(argv[2], f_string(item, "id"), detail, sizeof(detail));
        if (text) plan_clean(text, false);
        printf("%s\t%s\t%s\t%s\n", state, f_string(item, "id"), detail[0] ? detail : "-", text ? text : "");
        free(text);
    }
    json_object_put(goal.document);
    return NULL;
}

/* The criteria with what the measurement says of each, and how many hold. */
static json_object *criteria_json(const struct standing *goal, const char *records, int64_t *passing, int64_t *failing) {
    json_object *rows = json_object_new_array();
    for (size_t i = 0; i < goal->count; i++) {
        json_object *item = json_object_array_get_idx(goal->list, i), *row = json_object_new_object();
        char detail[EPIC_TEXT];
        const char *state = verdict(records, f_string(item, "id"), detail, sizeof(detail));
        f_string_add(row, "id", f_string(item, "id")); f_string_add(row, "criterion", f_string(item, "criterion"));
        f_string_add(row, "state", state); f_nullable_add(row, "detail", detail[0] ? detail : NULL);
        json_object_array_add(rows, row);
        *passing += !strcmp(state, "pass"); *failing += !strcmp(state, "fail");
    }
    return rows;
}

/* epic-standing-json <goal.json> <records|""> <name> <commit|""> <branch|"">
 * <measured-at|0> <every>: the answer of hydra goal status --json. */
static json_object *json_command(int argc, char **argv) {
    struct standing goal;
    json_object *data;
    int64_t passing = 0, failing = 0;
    if (argc != 8 || !standing_open(&goal, argv[1])) return unreadable();
    data = json_object_new_object();
    f_string_add(data, "name", argv[3]); f_string_add(data, "goal", goal.goal); f_string_add(data, "every", argv[7]);
    f_nullable_add(data, "commit", argv[4][0] ? argv[4] : NULL); f_nullable_add(data, "branch", argv[5][0] ? argv[5] : NULL);
    f_nullable_int_add(data, "measured_at", strtoll(argv[6], NULL, 10) > 0 ? strtoll(argv[6], NULL, 10) : -1);
    json_object_object_add(data, "criteria", criteria_json(&goal, argv[2], &passing, &failing));
    f_int_add(data, "passing", passing); f_int_add(data, "failing", failing); f_int_add(data, "total", (int64_t)goal.count);
    json_object_put(goal.document);
    return f_success("goal status", data);
}

/* What the agent that is woken reads: the goal, where it was measured and
 * each criterion that fails with its command. */
static char *event_text(const struct standing *goal, const char *records, const char *commit, const char *branch, struct hydra_text *ids, size_t *failing) {
    struct hydra_text text = {0}, holds = {0};
    char *held;
    hydra_text_format(&text, "The goal: %s\nMeasured on the branch %s at commit %.12s. These criteria fail:\n", goal->goal, branch, commit);
    for (size_t i = 0; i < goal->count; i++) {
        json_object *item = json_object_array_get_idx(goal->list, i);
        char detail[EPIC_TEXT], command[1024];
        const char *id = f_string(item, "id"), *state = verdict(records, id, detail, sizeof(detail));
        if (!strcmp(state, "pass")) { hydra_text_format(&holds, "%s%s", holds.length ? ", " : "", id); continue; }
        if (strcmp(state, "fail")) continue;
        plan_argv_text(f_field(item, "run"), command, sizeof(command));
        hydra_text_format(&text, "- %s: %s (%s; its command: %s)\n", id, f_string(item, "criterion"), detail[0] ? detail : "failed", command);
        hydra_text_format(ids, "%s%s", (*failing)++ ? "," : "", id);
    }
    if ((held = hydra_text_take(&holds)) && held[0]) hydra_text_format(&text, "These hold: %s\n", held);
    free(held);
    return hydra_text_take(&text);
}

/* epic-standing-event <goal.json> <records> <name> <commit> <branch>: the
 * event for hydra wake on one line when a criterion fails, nothing when all
 * hold. The same criteria failing on the same commit are the same event, so
 * they start one agent. */
static json_object *event_command(int argc, char **argv) {
    struct standing goal;
    struct hydra_text ids = {0};
    json_object *event;
    char *text, *failed, id[200], title[300], digest[65] = "";
    size_t failing = 0;
    bool made;
    if (argc != 6 || !standing_open(&goal, argv[1])) return unreadable();
    text = event_text(&goal, argv[2], argv[4], argv[5], &ids, &failing);
    failed = hydra_text_take(&ids);
    /* The ID names every failing criterion: the first ones as they are, and
     * all of them through a digest, so that one more failing is a new event. */
    if (failed) f_sha256_text(failed, strlen(failed), digest);
    made = text && failed && !f_format(id, sizeof(id), "%.120s~%.16s@%.12s", failed, digest, argv[4]) &&
        !f_format(title, sizeof(title), "The goal %s does not hold: %zu of %zu criteria fail", argv[3], failing, goal.count);
    if (made && failing) {
        event = json_object_new_object();
        f_string_add(event, "id", id); f_string_add(event, "title", title); f_string_add(event, "text", text);
        f_string_add(event, "about", argv[3]); f_string_add(event, "kind", "goal");
        puts(json_object_to_json_string_ext(event, JSON_C_TO_STRING_PLAIN));
        json_object_put(event);
    }
    free(text); free(failed); json_object_put(goal.document);
    return made ? NULL : unreadable();
}

json_object *epic_standing_cli(int argc, char **argv) {
    if (!strcmp(argv[0], "epic-standing-read")) return read_command(argc, argv);
    if (!strcmp(argv[0], "epic-standing-rows")) return rows_command(argc, argv);
    if (!strcmp(argv[0], "epic-standing-json")) return json_command(argc, argv);
    if (!strcmp(argv[0], "epic-standing-event")) return event_command(argc, argv);
    return plan_failure("goal", "invalid_arguments", "unknown goal command", "run hydra goal --help");
}
