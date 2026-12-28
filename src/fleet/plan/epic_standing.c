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

json_object *standing_read(const char *file, json_object **kept) {
    static const char *const keys[] = {"goal", "done_when", NULL};
    json_object *draft = plan_read(file), *errors = json_object_new_array(), *out = json_object_new_object(), *refused;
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
    refused = epic_refused(errors);
    if (refused) { json_object_put(out); out = NULL; }
    *kept = out;
    return refused;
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

bool standing_open(struct standing *goal, const char *file) {
    goal->document = plan_read(file);
    goal->list = f_field(goal->document, "done_when");
    goal->goal = f_string(goal->document, "goal");
    if (!goal->goal || !plan_list(goal->list, 1, EPIC_CRITERIA)) { json_object_put(goal->document); return false; }
    goal->count = json_object_array_length(goal->list);
    return true;
}

void standing_close(struct standing *goal) { json_object_put(goal->document); goal->document = NULL; }

size_t standing_passing(const struct standing *goal, const char *records) {
    size_t passing = 0; char detail[EPIC_TEXT];
    for (size_t i = 0; i < goal->count; i++) passing += !strcmp(verdict(records, f_string(json_object_array_get_idx(goal->list, i), "id"), detail, sizeof(detail)), "pass");
    return passing;
}
void standing_print(const struct standing *goal, const char *records) {
    for (size_t i = 0; i < goal->count; i++) {
        json_object *item = json_object_array_get_idx(goal->list, i);
        char detail[EPIC_TEXT];
        const char *id = f_string(item, "id"), *state = verdict(records, id, detail, sizeof(detail));
        printf("  %-4s  %s  ", state, id);
        epic_line(f_string(item, "criterion") ? f_string(item, "criterion") : "", EPIC_CRITERION_LIMIT);
        if (!strcmp(state, "fail")) printf(" (%s; its output: %s/%s.log)", detail[0] ? detail : "-", records, id);
        putchar('\n');
    }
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

json_object *standing_json(const struct standing *goal, const struct standing_measured *at, const char *name, const char *every) {
    json_object *data = json_object_new_object();
    int64_t passing = 0, failing = 0;
    f_string_add(data, "name", name); f_string_add(data, "goal", goal->goal); f_string_add(data, "every", every);
    f_nullable_add(data, "commit", at->commit[0] ? at->commit : NULL); f_nullable_add(data, "branch", at->branch[0] ? at->branch : NULL);
    f_nullable_int_add(data, "measured_at", at->time > 0 ? at->time : -1);
    json_object_object_add(data, "criteria", criteria_json(goal, at->records, &passing, &failing));
    f_int_add(data, "passing", passing); f_int_add(data, "failing", failing); f_int_add(data, "total", (int64_t)goal->count);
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

/* The same criteria failing on the same commit are the same event, so they
 * start one agent. */
bool standing_event(const struct standing *goal, const struct standing_measured *at, const char *name, char **line) {
    struct hydra_text ids = {0};
    json_object *event;
    char *text, *failed, id[200], title[300], digest[65] = "";
    size_t failing = 0;
    bool made;
    text = event_text(goal, at->records, at->commit, at->branch, &ids, &failing);
    failed = hydra_text_take(&ids);
    /* The ID names every failing criterion: the first ones as they are, and
     * all of them through a digest, so that one more failing is a new event. */
    if (failed) f_sha256_text(failed, strlen(failed), digest);
    made = text && failed && !f_format(id, sizeof(id), "%.120s~%.16s@%.12s", failed, digest, at->commit) &&
        !f_format(title, sizeof(title), "The goal %s does not hold: %zu of %zu criteria fail", name, failing, goal->count);
    *line = NULL;
    if (made && failing) {
        event = json_object_new_object();
        f_string_add(event, "id", id); f_string_add(event, "title", title); f_string_add(event, "text", text);
        f_string_add(event, "about", name); f_string_add(event, "kind", "goal");
        *line = strdup(json_object_to_json_string_ext(event, JSON_C_TO_STRING_PLAIN)); made = *line != NULL;
        json_object_put(event);
    }
    free(text); free(failed);
    return made;
}
