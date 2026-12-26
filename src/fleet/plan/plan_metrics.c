#include "fleet/plan/plan_inspect.h"
#include "fleet/task/task.h"
#include <string.h>

static bool range_valid(json_object *range) {
    if (!plan_list(range, 2, 2)) return false;
    json_object *low = json_object_array_get_idx(range, 0), *high = json_object_array_get_idx(range, 1);
    return json_object_is_type(low, json_type_int) && json_object_is_type(high, json_type_int) &&
        json_object_get_int64(low) >= 0 && json_object_get_int64(high) >= json_object_get_int64(low) &&
        json_object_get_int64(high) <= INT64_C(1000000000000);
}
bool pi_estimates_valid(json_object *estimates, json_object *compiled) {
    static const char *const keys[] = {"source", "cost_unit", "steps", NULL};
    static const char *const row_keys[] = {"milliseconds", "cost_microunits", NULL};
    json_object *steps = f_field(estimates, "steps"), *plan_steps = f_field(f_field(compiled, "plan"), "steps");
    if (!task_keys(estimates, keys) || !plan_text(f_field(estimates, "source")) ||
        !plan_text(f_field(estimates, "cost_unit")) || !json_object_is_type(steps, json_type_object)) return false;
    json_object_object_foreach(steps, id, row) {
        if (plan_index(plan_steps, id) < 0 || !task_keys(row, row_keys)) return false;
        if (f_field(row, "milliseconds") && !range_valid(f_field(row, "milliseconds"))) return false;
        if (f_field(row, "cost_microunits") && !range_valid(f_field(row, "cost_microunits"))) return false;
    }
    return true;
}
json_object *pi_range(int64_t low, int64_t high) {
    json_object *out = json_object_new_array();
    json_object_array_add(out, json_object_new_int64(low));
    json_object_array_add(out, json_object_new_int64(high)); return out;
}
json_object *pi_sum(json_object *steps, json_object *estimates, const char *metric, const bool *selected) {
    int64_t totals[2] = {0, 0};
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        const char *id = f_string(json_object_array_get_idx(steps, i), "id");
        if (selected && !selected[i]) continue;
        json_object *values = f_field(f_field(f_field(estimates, "steps"), id), metric);
        if (!values) return NULL;
        for (size_t j = 0; j < 2; j++) totals[j] += json_object_get_int64(json_object_array_get_idx(values, j));
    }
    return pi_range(totals[0], totals[1]);
}
/* A step's longest path so far, over the totals of its dependencies. */
static void longest_before(json_object *steps, size_t i, int64_t longest[][2]) {
    json_object *needs = f_field(json_object_array_get_idx(steps, i), "needs");
    for (size_t j = 0; j < json_object_array_length(needs); j++) {
        int d = plan_index(steps, f_text(json_object_array_get_idx(needs, j)));
        for (size_t k = 0; d >= 0 && k < 2; k++) if (longest[d][k] > longest[i][k]) longest[i][k] = longest[d][k];
    }
}
/* One pass in dependency order: each step's longest path is final when it is visited. */
json_object *pi_longest_path(json_object *steps, json_object *estimates, const size_t *order, size_t count, const bool *required, const bool *end) {
    int64_t longest[PLAN_STEPS][2] = {{0}}, best[2] = {0, 0}; bool any = !end;
    for (size_t at = 0; at < count; at++) {
        size_t i = order[at];
        json_object *duration = f_field(f_field(f_field(estimates, "steps"), f_string(json_object_array_get_idx(steps, i), "id")), "milliseconds");
        if (required && !required[i]) continue;
        if (!duration) return NULL;
        longest_before(steps, i, longest);
        for (size_t k = 0; k < 2; k++) {
            longest[i][k] += json_object_get_int64(json_object_array_get_idx(duration, k));
            if ((!end || end[i]) && longest[i][k] > best[k]) best[k] = longest[i][k];
        }
        any = any || end[i];
    }
    return any ? pi_range(best[0], best[1]) : NULL;
}
static json_object *critical_path(json_object *steps, json_object *estimates) {
    size_t order[PLAN_STEPS], count = plan_order(steps, order);
    return count == json_object_array_length(steps) ? pi_longest_path(steps, estimates, order, count, NULL, NULL) : NULL;
}
static bool budget_conflict(json_object *plan, json_object *estimates, json_object *path) {
    json_object *steps = f_field(plan, "steps");
    int64_t deadline = json_object_get_int64(f_field(f_field(plan, "envelope"), "timeout_seconds")) * 1000;
    if (path && json_object_get_int64(json_object_array_get_idx(path, 0)) > deadline) return true;
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i), *timeout = f_field(f_field(step, "args"), "timeout");
        json_object *duration = f_field(f_field(f_field(estimates, "steps"), f_string(step, "id")), "milliseconds");
        if (timeout && duration && json_object_get_int64(json_object_array_get_idx(duration, 0)) > json_object_get_int64(timeout) * 1000) return true;
    }
    return false;
}
json_object *pi_metrics(json_object *compiled, json_object *estimates) {
    json_object *out = json_object_new_object(), *plan = f_field(compiled, "plan"), *steps = f_field(plan, "steps");
    size_t edges = 0, verifies = 0;
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i);
        edges += json_object_array_length(f_field(step, "needs"));
        if (!strcmp(f_string(step, "role"), "verify")) verifies++;
    }
    json_object_object_add(out, "nodes", json_object_new_int64((int64_t)json_object_array_length(steps)));
    json_object_object_add(out, "edges", json_object_new_int64((int64_t)edges));
    json_object_object_add(out, "verification_steps", json_object_new_int64((int64_t)verifies));
    json_object_object_add(out, "hard_budgets", json_object_get(f_field(plan, "envelope")));
    json_object_object_add(out, "estimates", json_object_get(estimates));
    json_object *path = critical_path(steps, estimates);
    json_object_object_add(out, "critical_path_milliseconds", path);
    json_object_object_add(out, "estimate_budget_conflict", estimates ? json_object_new_boolean(budget_conflict(plan, estimates, path)) : NULL);
    json_object_object_add(out, "total_work_milliseconds", pi_sum(steps, estimates, "milliseconds", NULL));
    json_object_object_add(out, "cost_microunits", pi_sum(steps, estimates, "cost_microunits", NULL));
    json_object_object_add(out, "transfer_bytes", NULL); json_object_object_add(out, "rework_probability", NULL);
    f_string_add(out, "limits", "Ranges are supplied estimates, not calibrated confidence. Critical path ignores resource contention, transfers, queueing and recovery. Timeouts are hard budgets, not runtime estimates. Scheduling and host placement remain separate.");
    return out;
}
