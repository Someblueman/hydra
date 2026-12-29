#include "fleet/workflow/workflow_data.h"
#include "fleet/workflow/workflow_attention_internal.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* What a run asks the user: approvals and messages, and whether the asker is
 * still the one that asked. */
void
wa_unknown(struct wa *w, const char *reason, const char *run, const char *step, const char *attempt, const char *head, const char *instance, const char *request, const char *binding, json_object * semantic)
{
    w->partial = true;
    wa_add(w, "unknown", reason, run, step, attempt, head, instance, request, binding, "unknown", "inspect recorded workflow evidence", semantic, false);
}
static int
expiry(const char *s)
{
    int64_t         n;
    if (!wa_number(s, &n))
        return 2;
    if (!n)
        return 0;
    return n <= (int64_t) time(NULL) ? 1 : 0;
}
bool
wa_receipt_ok(json_object *r, const char *attempt, json_object *declarations)
{
    json_object    *files;
    if (!r || !f_number_is(r, "schema_version", 1) || (files = f_field(r, "files")) == NULL || !json_object_is_type(files, json_type_object))
        return false;
    if (!declarations || !json_object_is_type(declarations, json_type_object) || json_object_object_length(files) != json_object_object_length(declarations))
        return false;
    json_object_object_foreach(files, name, file) {
        json_object    *declaration = f_field(declarations, name), *actual;
        char            path[F_PATH], artifact_dir[F_PATH];
        if (!f_field(declarations, name)) return false;
        if (!f_name(name) || f_path(artifact_dir, sizeof(artifact_dir), attempt, "artifacts") || !wa_directory(artifact_dir) ||
            f_path(path, sizeof(path), artifact_dir, name) || !(actual = wd_file(path, declaration)))
            return false;
        if (!wd_same_file(file, actual)) { json_object_put(actual); return false; }
        json_object_put(actual);
    } return true;
}
static bool
request_binding_ok(const char *state, const char *request_state, const char *head, const char *instance,
                   const char *binding, const char *bound_head, const char *bound_instance,
                   const char *binding_path, char digest[65])
{
    if (!state || strcmp(state, "waiting-approval") || !request_state || strcmp(request_state, "pending")) return false;
    if (!head || !instance || !binding || !bound_head || !bound_instance || strcmp(bound_instance, instance)) return false;
    if (!wa_reg(binding_path) || !wa_git_hash(binding_path, digest) || strcmp(binding, digest)) return false;
    return wa_id(bound_head, "head_") && !strcmp(head, bound_head) &&
        wa_binding_identity_ok(binding_path, bound_head, instance);
}
struct wa_request {
    char p[F_PATH], ap[F_PATH], aid[80], digest[65];
    char *rid, *state, *head, *instance, *binding, *expires, *message, *attempts;
    char *bound_head, *bound_instance, *request_state;
    int64_t attempt_number;
};
static bool
request_attempt(struct wa_request *r, struct wa *w, const char *run, const char *step,
                json_object *sem)
{
    if (!r->attempts || !strcmp(r->attempts, "0")) { r->aid[0] = 0; return true; }
    if (!wa_number(r->attempts, &r->attempt_number) || r->attempt_number > 11) {
        wa_unknown(w, "invalid_attempt", run, step, NULL, r->head, r->instance, r->rid, r->binding, sem);
        return false;
    }
    snprintf(r->aid, sizeof(r->aid), "attempt-%s", r->attempts);
    return true;
}
static bool
request_open(struct wa_request *r, struct wa *w, const char *run, const char *rd,
             const char *step, const char *sd, json_object *sem)
{
    r->rid = wa_scalar_at(sd, "request-id");
    if (!r->rid || !wa_id(r->rid, "step_")) {
        wa_unknown(w, r->rid ? "malformed_request" : "missing_request", run, step, NULL, NULL, NULL, r->rid, NULL, sem);
        return false;
    }
    if (f_path(r->p, sizeof(r->p), rd, "approvals") || !wa_directory(r->p) ||
        f_path(r->ap, sizeof(r->ap), r->p, r->rid) || !wa_directory(r->ap)) {
        wa_unknown(w, "missing_request", run, step, NULL, NULL, NULL, r->rid, NULL, sem);
        return false;
    }
    r->request_state = wa_scalar_at(r->ap, "step-id");
    if (!r->request_state || strcmp(r->request_state, step)) {
        wa_unknown(w, "request_step_mismatch", run, step, NULL, NULL, NULL, r->rid, NULL, sem);
        return false;
    }
    free(r->request_state); r->request_state = NULL;
    return true;
}
static bool
request_collect(struct wa_request *r, struct wa *w, const char *run, const char *rd,
                const char *step, const char *sd, json_object *sem)
{
    if (!request_open(r, w, run, rd, step, sd, sem)) return false;
    r->state = wa_scalar_at(sd, "state");
    r->request_state = wa_scalar_at(r->ap, "state");
    if (r->request_state && (!strcmp(r->request_state, "approve") || !strcmp(r->request_state, "reject")) && r->state && strcmp(r->state, "waiting-approval"))
        return false;
    r->head = wa_scalar_at(r->ap, "head");
    r->binding = wa_scalar_at(r->ap, "binding-hash");
    r->expires = wa_scalar_at(r->ap, "expires-at");
    r->message = wa_scalar_at(r->ap, "message");
    r->attempts = wa_scalar_at(sd, "attempts");
    return request_attempt(r, w, run, step, sem);
}
static void
request_release(struct wa_request *r)
{
    free(r->rid); free(r->state); free(r->head); free(r->instance); free(r->binding);
    free(r->expires); free(r->message); free(r->attempts); free(r->bound_head);
    free(r->bound_instance); free(r->request_state);
}
/* The question a request asks, when it is still open. */
static void
request_question(json_object *item, const struct wa_request *r)
{
    if (item && r->message && *r->message) f_string_add(item, "question", r->message);
}
static void
request_bind_and_emit(struct wa_request *r, struct wa *w, const char *run, const char *step,
                      json_object *sem)
{
    char resolved_head[F_PATH];
    json_object *item = NULL;
    int ex;
    if (r->head && !wa_head_resolve(w, r->head, resolved_head, &r->instance)) {
        wa_unknown(w, "approval_binding_unknown", run, step, r->aid, r->head, NULL, r->rid, r->binding, sem);
        return;
    }
    r->bound_head = f_path(r->p, sizeof(r->p), r->ap, "binding.tsv") ? NULL : wa_pair_value(r->p, "head");
    if (r->bound_head) r->bound_instance = wa_head_instance(w, r->bound_head);
    if (!request_binding_ok(r->state, r->request_state, resolved_head, r->instance, r->binding, r->bound_head, r->bound_instance, r->p, r->digest)) {
        wa_unknown(w, "approval_binding_unknown", run, step, r->aid, r->head, r->instance, r->rid, r->binding, sem);
        return;
    }
    free(r->head); r->head = r->bound_head; r->bound_head = NULL;
    f_string_add(sem, "state", r->state); f_string_add(sem, "message", r->message ? r->message : "");
    f_string_add(sem, "expires_at", r->expires ? r->expires : ""); f_string_add(sem, "binding", r->binding);
    ex = expiry(r->expires);
    if (ex == 2) wa_unknown(w, "malformed_expiry", run, step, r->aid, r->head, r->instance, r->rid, r->binding, sem);
    else item = wa_add(w, ex == 1 ? "approval_expired" : "approval", ex == 1 ? "approval_expired" : "approval_pending", run, step, r->aid, r->head, r->instance, r->rid, r->binding, ex == 1 ? "expired" : "fresh", "inspect workflow request", sem, true);
    request_question(item, r);
}
void
wa_request(struct wa *w, const char *run, const char *rd, const char *step, const char *sd)
{
    struct wa_request r = {0};
    json_object    *sem = json_object_new_object();
    if (!request_collect(&r, w, run, rd, step, sd, sem)) goto done;
    request_bind_and_emit(&r, w, run, step, sem);
done:request_release(&r);
    json_object_put(sem);
}
