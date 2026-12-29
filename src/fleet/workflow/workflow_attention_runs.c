#include "fleet/plan/plan.h"
#include "fleet/workflow/workflow_attention_internal.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- failures ---------------------------------------------------------------
 * A failed step, or a run that failed or needs recovery without a failed step,
 * needs the user's decision. It stays listed, even when marked seen, until the
 * step succeeds or a later run of the same workflow from the same planning head
 * succeeds. Nothing here infers why it failed beyond the recorded evidence. */
/* created-at is UTC ISO 8601 (YYYY-MM-DDTHH:MM:SSZ), so later times sort
 * later as text; anything else is unknown and never resolves a failure. */
static char *
created_at(const char *rd)
{
    static const char shape[] = "dddd-dd-ddTdd:dd:ddZ";
    char *text = wa_scalar_at(rd, "created-at");
    size_t i;
    if (!text || strlen(text) != sizeof(shape) - 1U) { free(text); return NULL; }
    for (i = 0; shape[i]; i++) {
        bool digit = text[i] >= '0' && text[i] <= '9';
        if (shape[i] == 'd' ? !digit : text[i] != shape[i]) { free(text); return NULL; }
    }
    return text;
}
static bool
same_text(const char *a, const char *b)
{
    return (!a && !b) || (a && b && !strcmp(a, b));
}
/* A run that still goes or waits: whatever has not reached a final state. */
bool
wa_state_live(const char *state)
{
    return state && strcmp(state, "succeeded") && strcmp(state, "failed") && strcmp(state, "cancelled");
}
void
wa_index_run(struct wa *w, const char *run, const char *rd)
{
    struct wa_run *r;
    char *state;
    size_t length = strlen(run);
    if (w->indexed >= WA_INDEX || length >= sizeof(w->index[0].id)) return;
    r = &w->index[w->indexed++];
    memcpy(r->id, run, length + 1U);
    r->workflow = wa_scalar_at(rd, "workflow-id");
    r->planning = wa_scalar_at(rd, "planning-head");
    r->created = created_at(rd);
    state = wa_scalar_at(rd, "state");
    r->succeeded = state && !strcmp(state, "succeeded");
    r->live = wa_state_live(state);
    free(state);
}
void
wa_index_release(struct wa *w)
{
    for (size_t i = 0; i < w->indexed; i++) {
        free(w->index[i].workflow); free(w->index[i].planning); free(w->index[i].created);
    }
    w->indexed = 0;
}
bool
wa_superseded(const struct wa *w, const char *run, const char *rd)
{
    char *workflow = wa_scalar_at(rd, "workflow-id"), *planning = wa_scalar_at(rd, "planning-head"), *created = created_at(rd);
    bool found = false;
    for (size_t i = 0; workflow && created && !found && i < w->indexed; i++) {
        const struct wa_run *r = &w->index[i];
        found = r->succeeded && r->created && strcmp(r->id, run) && strcmp(r->created, created) > 0 &&
            same_text(r->workflow, workflow) && same_text(r->planning, planning);
    }
    free(workflow);
    free(planning);
    free(created);
    return found;
}
static bool
listed_id(json_object *array, const char *id)
{
    for (size_t i = 0; id && i < json_object_array_length(array); i++) {
        const char *entry = json_object_get_string(json_object_array_get_idx(array, i));
        if (entry && !strcmp(entry, id)) return true;
    }
    return false;
}
static void
failure_checks(json_object *plan, const char *step, json_object *checks)
{
    json_object *items = f_field(plan, "checks");
    for (size_t i = 0; json_object_is_type(items, json_type_array) && i < json_object_array_length(items); i++) {
        json_object *check = json_object_array_get_idx(items, i);
        const char *id = f_string(check, "id"), *owner = f_string(check, "step");
        if (id && owner && !strcmp(owner, step) && f_name(id)) json_object_array_add(checks, json_object_new_string(id));
    }
}
/* The compiled plan names the checks a step runs and the requirements those
 * checks decide; a step without checks (or a planless run) lists none. */
static void
failure_requirements(const char *rd, const char *step, json_object *checks, json_object *requirements)
{
    char path[F_PATH];
    json_object *compiled, *items;
    if (f_path(path, sizeof(path), rd, "compiled.json") || !wa_reg(path) || !(compiled = plan_read(path))) return;
    failure_checks(f_field(compiled, "plan"), step, checks);
    items = f_field(f_field(compiled, "plan"), "requirements");
    for (size_t i = 0; json_object_is_type(items, json_type_array) && i < json_object_array_length(items); i++) {
        json_object *requirement = json_object_array_get_idx(items, i);
        const char *id = f_string(requirement, "id");
        if (id && f_name(id) && listed_id(checks, f_string(requirement, "check")))
            json_object_array_add(requirements, json_object_new_string(id));
    }
    json_object_put(compiled);
}
static bool
failure_attempt(const char *sd, char aid[32], char ap[F_PATH])
{
    char *attempts = wa_scalar_at(sd, "attempts");
    int64_t n = 0;
    bool ok = attempts && wa_number(attempts, &n) && n >= 1 && n <= 11 &&
        snprintf(aid, 32, "attempt-%s", attempts) < 32 && !f_path(ap, F_PATH, sd, aid) && wa_directory(ap);
    free(attempts);
    if (!ok) aid[0] = 0;
    return ok;
}
static void
failure_evidence(const char *ap, json_object *sem)
{
    static const char *const names[] = {"exit-code", "failure-class", "completed-at"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) wa_retained_scalar(ap, names[i], sem);
}
static void
failure_emit(struct wa *w, const char *run, const char *step, const char *aid, const char *reason,
             char *head, char *instance, json_object *sem, json_object *requirements)
{
    json_object *item = wa_add(w, "failure", reason, run, step, aid, head, instance, NULL, NULL, "fresh",
                            "review the failed evidence, then send the plan back or retry", sem, true);
    if (!item) return;
    w->failures++;
    json_object_object_add(item, "requirements", json_object_get(requirements));
}
static const char *
failure_reason(const char *state, json_object *checks)
{
    if (strcmp(state, "failed")) return "step_recovery_required";
    return json_object_array_length(checks) ? "check_failed" : "step_failed";
}
void
wa_failure(struct wa *w, const char *run, const char *rd, const char *step, const char *sd, const char *state)
{
    char ap[F_PATH], aid[32];
    char *head = NULL, *instance = NULL, *run_state = wa_scalar_at(rd, "state");
    json_object *sem = json_object_new_object(), *checks = json_object_new_array(), *requirements = json_object_new_array();
    if (failure_attempt(sd, aid, ap)) {
        wa_result_identity(ap, &head, &instance);
        failure_evidence(ap, sem);
    }
    failure_requirements(rd, step, checks, requirements);
    f_string_add(sem, "state", state);
    f_string_add(sem, "run_state", run_state ? run_state : "");
    json_object_object_add(sem, "checks", json_object_get(checks));
    json_object_object_add(sem, "requirements", json_object_get(requirements));
    failure_emit(w, run, step, aid[0] ? aid : NULL, failure_reason(state, checks), head, instance, sem, requirements);
    free(head); free(instance); free(run_state);
    json_object_put(checks); json_object_put(requirements); json_object_put(sem);
}
/* A run that failed (for example its delivery check rejected the result) or
 * needs recovery, with no failed step to point at, is one run-level item. */
void
wa_run_failure(struct wa *w, const char *run, const char *rd)
{
    char *state = wa_scalar_at(rd, "state");
    json_object *sem, *none;
    if (!state || (strcmp(state, "failed") && strcmp(state, "recovery-required"))) { free(state); return; }
    sem = json_object_new_object(); none = json_object_new_array();
    f_string_add(sem, "run_state", state);
    failure_emit(w, run, NULL, NULL, strcmp(state, "failed") ? "run_recovery_required" : "run_failed",
                 NULL, NULL, sem, none);
    json_object_put(none); json_object_put(sem); free(state);
}
bool
wa_step_failed(const char *state)
{
    return state && (!strcmp(state, "failed") || !strcmp(state, "recovery-required"));
}
