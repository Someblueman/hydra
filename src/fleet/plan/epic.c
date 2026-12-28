#include "fleet/plan/epic.h"
#include "fleet/support/files.h"
#include "fleet/task/task.h"
#include <string.h>

static bool text_within(json_object *value, size_t limit) {
    return plan_text(value) && strlen(f_text(value)) <= limit;
}

static json_object *part_needs(json_object *part, const char *path, json_object *errors) {
    json_object *needs = f_field(part, "needs"), *out = json_object_new_array();
    if (!needs) return out;
    if (!plan_list(needs, 0, EPIC_PARTS)) { plan_error(errors, path, "invalid_part", "needs is a list of part IDs"); return out; }
    for (size_t i = 0; i < json_object_array_length(needs); i++) {
        const char *need = f_text(json_object_array_get_idx(needs, i));
        if (!plan_id(need)) plan_error(errors, path, "invalid_part", "needs is a list of part IDs");
        else if (!plan_has(out, need)) json_object_array_add(out, json_object_new_string(need));
    }
    return out;
}

/* Hydra names what an epic's plans create, so that parts cannot collide. */
static json_object *part_plan(json_object *part, const char *path, json_object *errors) {
    json_object *plan = f_field(part, "plan");
    if (!plan) return NULL;
    if (!plan_simple(plan)) plan_error(errors, path, "invalid_part", "plan must be a short plan (\"plan\": \"simple-1\"); see hydra plan schema");
    else if (f_field(plan, "id") || f_field(plan, "worker")) plan_error(errors, path, "invalid_part", "leave out id and worker in a part's plan; Hydra names them after the epic and the part");
    return plan;
}

static void part_objective(json_object *part, json_object *plan, json_object *out, const char *path, json_object *errors) {
    json_object *objective = f_field(part, "objective") ? f_field(part, "objective") : f_field(plan, "objective");
    if (!text_within(objective, EPIC_OBJECTIVE_LIMIT)) plan_error(errors, path, "invalid_part", "a part needs an objective, or a plan with one, of 1 to 4000 bytes");
    f_string_add(out, "objective", f_text(objective) ? f_text(objective) : "");
}

/* A milestone has no work of its own: what it asks stands for its objective.
 * An epic that Hydra wrote out has it there, with "milestone": true. */
static void part_milestone(json_object *part, json_object *out, const char *path, json_object *errors) {
    json_object *asks = f_field(part, "milestone"), *needs = f_field(part, "needs");
    bool written = json_object_is_type(asks, json_type_boolean) && json_object_get_boolean(asks);
    if (written) asks = f_field(part, "objective");
    if (!text_within(asks, EPIC_OBJECTIVE_LIMIT) || f_field(part, "plan") || (!written && f_field(part, "objective")) || !plan_list(needs, 1, EPIC_PARTS))
        plan_error(errors, path, "invalid_part", "a milestone says what to judge there in 1 to 4000 bytes, needs at least one part, and has no plan and no objective");
    f_string_add(out, "objective", f_text(asks) ? f_text(asks) : "");
    json_object_object_add(out, "milestone", json_object_new_boolean(true));
}

static json_object *normal_part(json_object *part, size_t index, json_object *errors) {
    const char *const keys[] = {"id", "objective", "needs", "plan", "milestone", NULL};
    json_object *out = json_object_new_object(), *plan;
    char path[80];
    (void)f_format(path, sizeof(path), "parts[%zu]", index);
    if (!task_keys(part, keys)) { plan_error(errors, path, "invalid_part", "a part has only id, objective, needs and plan, or milestone"); return out; }
    if (!plan_id(f_string(part, "id")) || strlen(f_string(part, "id")) > EPIC_PART_LIMIT)
        plan_error(errors, path, "invalid_part", "id must be lowercase letters and digits separated by single - or _, at most 32 characters");
    f_string_add(out, "id", f_string(part, "id") ? f_string(part, "id") : "");
    plan = part_plan(part, path, errors);
    if (f_field(part, "milestone")) part_milestone(part, out, path, errors);
    else part_objective(part, plan, out, path, errors);
    json_object_object_add(out, "needs", part_needs(part, path, errors));
    if (plan) json_object_object_add(out, "plan", json_object_get(plan));
    return out;
}

int64_t epic_criterion_seconds(json_object *criterion) {
    json_object *timeout = f_field(criterion, "timeout");
    return timeout ? json_object_get_int64(timeout) : EPIC_CHECK_SECONDS;
}

static bool criterion_ok(json_object *item, json_object *seen) {
    const char *const keys[] = {"id", "criterion", "run", "timeout", NULL};
    json_object *run = f_field(item, "run"), *timeout = f_field(item, "timeout");
    const char *id = f_string(item, "id");
    if (!task_keys(item, keys) || !plan_id(id) || strlen(id) > EPIC_PART_LIMIT || plan_has(seen, id)) return false;
    if (!text_within(f_field(item, "criterion"), EPIC_CRITERION_LIMIT) || !plan_list(run, 1, 64)) return false;
    for (size_t i = 0; i < json_object_array_length(run); i++)
        if (!json_object_is_type(json_object_array_get_idx(run, i), json_type_string)) return false;
    if (!f_text(json_object_array_get_idx(run, 0))[0]) return false;
    return !timeout || (json_object_is_type(timeout, json_type_int) && json_object_get_int64(timeout) >= 1 && json_object_get_int64(timeout) <= 86400);
}
/* The goal's own criteria; an epic without them has no such member. */
void epic_criteria_normal(json_object *draft, json_object *out, json_object *errors) {
    json_object *list = f_field(draft, "done_when"), *seen;
    if (!list) return;
    if (!plan_list(list, 1, EPIC_CRITERIA)) { plan_error(errors, "done_when", "invalid_criterion", "done_when is a list of 1 to 32 criteria; leave it out when the goal has none"); return; }
    seen = json_object_new_array();
    for (size_t i = 0; i < json_object_array_length(list); i++) {
        json_object *item = json_object_array_get_idx(list, i);
        char path[80];
        if (criterion_ok(item, seen)) { json_object_array_add(seen, json_object_new_string(f_string(item, "id"))); continue; }
        if (!f_format(path, sizeof(path), "done_when[%zu]", i))
            plan_error(errors, path, "invalid_criterion", "a criterion has a unique id (lowercase letters and digits separated by single - or _, at most 32 characters), criterion (what has to hold, 1 to 400 bytes), run (its command as a list of 1 to 64 strings) and optionally timeout (whole seconds from 1 to 86400)");
    }
    json_object_put(seen);
    json_object_object_add(out, "done_when", plan_canonical(list));
}

static void check_graph(json_object *parts, json_object *errors) {
    bool reach[PLAN_STEPS][PLAN_STEPS];
    size_t order[PLAN_STEPS], count = json_object_array_length(parts);
    for (size_t i = 0; i < count; i++)
        if (plan_index(parts, f_string(json_object_array_get_idx(parts, i), "id")) != (int)i) plan_error(errors, "parts", "duplicate_part", "two parts have the same id");
    plan_reachability(parts, reach, errors);
    if (plan_order(parts, order) != count) plan_error(errors, "parts", "dependency_cycle", "parts need each other in a circle, so none of them could start");
}

static void normal_id(json_object *draft, json_object *out, json_object *errors) {
    char id[65];
    if (!f_field(draft, "id")) {
        plan_slug(f_string(draft, "goal"), "epic", id);
        id[EPIC_ID_LIMIT] = '\0';
        if (id[strlen(id) - 1] == '-') id[strlen(id) - 1] = '\0';
    }
    else if (!plan_id(f_string(draft, "id")) || strlen(f_string(draft, "id")) > EPIC_ID_LIMIT) {
        plan_error(errors, "id", "invalid_epic", "id must be lowercase letters and digits separated by single - or _, at most 24 characters");
        return;
    } else (void)f_copy(id, sizeof(id), f_string(draft, "id"));
    f_string_add(out, "id", id);
}

json_object *epic_normal(json_object *draft, json_object *errors) {
    const char *const keys[] = {"epic", "id", "goal", "parts", "done_when", NULL};
    const char *form = f_string(draft, "epic");
    json_object *parts = f_field(draft, "parts"), *out, *list;
    if (!form || strcmp(form, EPIC_FORM) || !task_keys(draft, keys)) {
        plan_error(errors, "$", "invalid_epic", "an epic has only epic (\"epic-1\"), goal and parts, and optionally id and done_when; see hydra epic schema");
        return NULL;
    }
    if (!text_within(f_field(draft, "goal"), EPIC_GOAL_LIMIT)) plan_error(errors, "goal", "invalid_epic", "goal must be text of 1 to 2000 bytes");
    if (!plan_list(parts, 1, EPIC_PARTS)) { plan_error(errors, "parts", "invalid_epic", "expected 1 to 63 parts"); return NULL; }
    parts = epic_fan_out(parts, errors);
    if (!plan_list(parts, 1, EPIC_PARTS)) { plan_error(errors, "parts", "invalid_epic", "expected 1 to 63 parts, counting the copies that each makes"); json_object_put(parts); return NULL; }
    out = json_object_new_object();
    list = json_object_new_array();
    f_string_add(out, "epic", EPIC_FORM);
    normal_id(draft, out, errors);
    f_string_add(out, "goal", f_string(draft, "goal") ? f_string(draft, "goal") : "");
    for (size_t i = 0; i < json_object_array_length(parts); i++) json_object_array_add(list, normal_part(json_object_array_get_idx(parts, i), i, errors));
    json_object_object_add(out, "parts", list);
    epic_criteria_normal(draft, out, errors);
    check_graph(list, errors);
    json_object_put(parts);
    if (!json_object_array_length(errors)) return out;
    json_object_put(out);
    return NULL;
}

/* Branches of an earlier attempt are kept, so another one needs new names. */
static void renamed(json_object *object, const char *key, int64_t attempt) {
    char name[96];
    if (!f_string(object, key) || f_format(name, sizeof(name), "%s-%lld", f_string(object, key), (long long)attempt)) return;
    f_string_add(object, key, name);
}

json_object *epic_part_plan(json_object *epic, const char *part, int64_t attempt) {
    json_object *source = f_field(plan_find(f_field(epic, "parts"), part), "plan"), *plan, *steps;
    char name[96];
    if (!source || f_format(name, sizeof(name), "%s-%s", f_string(epic, "id"), part)) return NULL;
    plan = plan_canonical(source);
    f_string_add(plan, "id", name);
    f_string_add(plan, "worker", name);
    if (attempt < 2) return plan;
    renamed(plan, "worker", attempt);
    steps = f_field(plan, "steps");
    for (size_t i = 0; json_object_is_type(steps, json_type_array) && i < json_object_array_length(steps); i++)
        renamed(json_object_array_get_idx(steps, i), "branch", attempt);
    return plan;
}

/* --- reading one --- */

json_object *epic_refused(json_object *errors) {
    json_object *result = NULL, *data;
    if (!json_object_array_length(errors)) { json_object_put(errors); return NULL; }
    result = plan_failure("epic", "invalid_epic", "the epic cannot be used; see data.diagnostics", "fix each listed problem and publish it again");
    data = json_object_new_object();
    json_object_object_add(data, "diagnostics", errors);
    json_object_object_add(result, "data", data);
    return result;
}
json_object *epic_draft(const char *file, json_object **refused) {
    json_object *errors = json_object_new_array(), *draft = plan_read(file), *epic = NULL;
    if (!draft) plan_error(errors, "$", "invalid_json", "expected a bounded UTF-8 JSON object without duplicate members");
    else epic = epic_normal(draft, errors);
    json_object_put(draft);
    if ((*refused = epic_refused(errors))) { json_object_put(epic); return NULL; }
    return epic;
}
json_object *epic_dropped(json_object *epic, char *const started[], size_t count) {
    json_object *errors = json_object_new_array();
    for (size_t i = 0; i < count; i++) {
        char message[160];
        if (plan_index(f_field(epic, "parts"), started[i]) >= 0) continue;
        (void)f_format(message, sizeof(message), "part %.64s has started, so the epic must keep it", started[i]);
        plan_error(errors, "parts", "started_part", message);
    }
    return epic_refused(errors);
}
