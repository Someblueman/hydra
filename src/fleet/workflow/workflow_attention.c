#include "fleet/workflow/workflow_attention.h"
#include "fleet/workflow/workflow_data.h"
#include "fleet/plan/plan.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define WA_RUNS 32U
#define WA_STEPS 512U
#define WA_ITEMS 512U
#define WA_INDEX 256U
/* What decides whether a failed run still needs the user: a later run of the
 * same workflow from the same planning head that succeeded resolves it. */
struct wa_run {
    char            id[96];
    char           *workflow, *planning, *created;
    bool            succeeded, live;
};
struct wa_entry { char id[96]; int64_t changed; bool live; };
struct wa {
    json_object    *items;
    const char     *project;
    char           *label;
    char            root[F_PATH];
    size_t          runs, steps, failures, indexed;
    bool            partial, truncated;
    struct wa_run   index[WA_INDEX];
};

static bool
id(const char *s, const char *prefix)
{
    size_t          i, n = strlen(prefix);
    if (!s || strncmp(s, prefix, n) || !s[n])
        return false;
    for (i = n; s[i]; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
            return false;
    return true;
}
static bool
reg(const char *p)
{
    struct stat     st;
    return !lstat(p, &st) && S_ISREG(st.st_mode);
}
static bool
directory(const char *p)
{
    struct stat     st;
    return !lstat(p, &st) && S_ISDIR(st.st_mode);
}
static bool
absent(const char *p)
{
    struct stat     st;
    return lstat(p, &st) && errno == ENOENT;
}
static char *
scalar(const char *p)
{
    char           *s, *n;
    if (!reg(p) || !(s = f_read(p, 4096)))
        return NULL;
    n = strchr(s, '\n');
    if (n) {
        *n = 0;
        if (n[1]) {
            free(s);
            return NULL;
        }
    } return s;
}
static char *
scalar_at(const char *directory, const char *name)
{
    char path[F_PATH];
    return f_path(path, sizeof(path), directory, name) ? NULL : scalar(path);
}
static void
nullable(json_object * o, const char *k, const char *v)
{
    json_object_object_add(o, k, v && *v ? json_object_new_string(v) : json_object_new_null());
}
static bool
number(const char *s, int64_t * out)
{
    char           *e;
    uintmax_t       n;
    size_t          i;
    if (!s || !*s)
        return false;
    for (i = 0; s[i]; i++)
        if (s[i] < '0' || s[i] > '9')
            return false;
    errno = 0;
    n = strtoumax(s, &e, 10);
    if (errno == ERANGE || *e || n > INT64_MAX)
        return false;
    *out = (int64_t) n;
    return true;
}
static bool
binding_identity_ok(const char *p, const char *head, const char *instance)
{
    char *s, *line, *save = NULL;
    unsigned heads = 0, instances = 0;
    bool head_ok = false, instance_ok = false;
    if (!reg(p) || (s = f_read(p, F_LIMIT)) == NULL) return false;
    for (line = strtok_r(s, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = 0;
        if (!strcmp(line, "head")) {
            heads++;
            head_ok = heads == 1 && !strcmp(tab + 1, head);
        } else if (!strcmp(line, "instance")) {
            instances++;
            instance_ok = instances == 1 && !strcmp(tab + 1, instance);
        }
    }
    free(s);
    return heads == 1 && instances == 1 && head_ok && instance_ok;
}
static char    *
pair_value(const char *p, const char *key)
{
    char           *s, *line, *save = NULL, *value = NULL;
    if (!reg(p) || !(s = f_read(p, F_LIMIT)))
        return NULL;
    for (line = strtok_r(s, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char           *tab = strchr(line, '\t');
        if (tab && (size_t) (tab - line) == strlen(key) && !strncmp(line, key, strlen(key))) {
            value = strdup(tab + 1);
            break;
        }
    }
    free(s);
    return value;
}
static bool
hash_text(const char *text, char digest[65])
{
    size_t length = strlen(text);
    if (!length || text[length - 1] != '\n') return false;
    length--;
    if (length != 40 && length != 64) return false;
    for (size_t i = 0; i < length; i++)
        if (!((text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f'))) return false;
    memcpy(digest, text, length); digest[length] = 0;
    return true;
}
static bool
git_hash(const char *path, char digest[65])
{
    char           *argv[] = {"git", "hash-object", (char *)path, NULL};
    struct f_capture cap = {0};
    bool            ok = !f_run(argv, NULL, 0, 30, &cap) && !cap.status && cap.out;
    if (ok) ok = hash_text(cap.out, digest);
    f_capture_free(&cap);
    return ok;
}
static bool
head_storage(struct wa *w, char project_dir[F_PATH], char project_path[F_PATH], char heads[F_PATH], DIR **dir)
{
    if (f_path(project_dir, F_PATH, w->root, "projects") || f_path(project_path, F_PATH, project_dir, w->project) ||
        f_path(heads, F_PATH, project_path, "heads") || !directory(heads)) return false;
    *dir = opendir(heads);
    return *dir != NULL;
}
static bool head_resolve(struct wa *w, const char *requested, char resolved[F_PATH], char **instance_out);
static bool
head_candidate(const char *heads, const char *name, const char *requested, char resolved[F_PATH], char **instance_out)
{
    char path[F_PATH], branch[F_PATH], *branch_value, *instance;
    if (f_path(path, sizeof(path), heads, name) || !directory(path) ||
        f_path(branch, sizeof(branch), path, "branch") || !(branch_value = scalar(branch))) return false;
    if (strcmp(name, requested) && strcmp(branch_value, requested)) {
        free(branch_value);
        return false;
    }
    free(branch_value);
    if (f_path(branch, sizeof(branch), path, "current-instance") || !(instance = scalar(branch))) return false;
    snprintf(resolved, F_PATH, "%s", name);
    *instance_out = instance;
    return true;
}
static char *
head_instance(struct wa *w, const char *head)
{
    char resolved[F_PATH], *instance = NULL;
    return head_resolve(w, head, resolved, &instance) ? instance : NULL;
}
static bool
head_scan_entry(const char *heads, const char *requested, const struct dirent *entry,
                char resolved[F_PATH], char **instance_out, bool found)
{
    char *instance = NULL;
    if (entry->d_name[0] == '.' || !id(entry->d_name, "head_")) return true;
    if (!head_candidate(heads, entry->d_name, requested, resolved, &instance)) return true;
    if (found) { free(instance); return false; }
    *instance_out = instance;
    return true;
}
static bool
head_resolve_scan(DIR *dir, const char *heads, const char *requested, char resolved[F_PATH], char **instance_out)
{
    bool found = false;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (!head_scan_entry(heads, requested, entry, resolved, instance_out, found)) return false;
        if (!*instance_out) continue;
        found = true;
    }
    return found;
}
static bool
head_resolve(struct wa *w, const char *requested, char resolved[F_PATH], char **instance_out)
{
    char project_dir[F_PATH], project_path[F_PATH], heads[F_PATH];
    DIR *dir;
    bool found;
    if (instance_out) *instance_out = NULL;
    if (!requested || !head_storage(w, project_dir, project_path, heads, &dir)) return false;
    found = head_resolve_scan(dir, heads, requested, resolved, instance_out);
    closedir(dir);
    return found;
}
static void
route(json_object * o, const char *kind, const char *run, const char *step, const char *attempt, bool nav)
{
    json_object    *r = json_object_new_object();
    f_string_add(r, "kind", kind);
    nullable(r, "run_id", run);
    nullable(r, "step_id", step);
    nullable(r, "attempt_id", attempt);
    json_object_object_add(r, "navigable", json_object_new_boolean(nav));
    json_object_object_add(r, "read_only", json_object_new_boolean(true));
    json_object_object_add(r, "fresh_action", json_object_new_boolean(false));
    json_object_object_add(o, "route", r);
}
static json_object *
add(struct wa *w, const char *kind, const char *reason, const char *run, const char *step, const char *attempt, const char *head, const char *instance, const char *request, const char *binding, const char *fresh, const char *next, json_object * semantic, bool nav){
    json_object    *o = json_object_new_object(), *rev = json_object_new_object();
    if (json_object_array_length(w->items) >= WA_ITEMS) {
        w->truncated = true;
        w->partial = true;
        json_object_put(o);
        json_object_put(rev);
        return NULL;
    }
    f_string_add(o, "kind", kind);
    f_string_add(o, "source", "workflow records");
    f_string_add(o, "reason", reason);
    f_string_add(o, "next_action", next);
    nullable(o, "project_id", w->project);
    nullable(o, "run_id", run);
    nullable(o, "step_id", step);
    nullable(o, "attempt_id", attempt);
    nullable(o, "head_id", head);
    nullable(o, "current_instance", instance);
    nullable(o, "request_id", request);
    nullable(o, "binding", binding);
    f_string_add(o, "freshness", fresh);
    json_object_object_add(o, "accepted", json_object_new_boolean(false));
    /* Presentation only: the label names the workflow and is not part of the
     * semantic revision or identity, so relabelling never resurfaces an item. */
    nullable(o, "label", w->label);
    f_string_add(rev, "kind", kind);
    nullable(rev, "project_id", w->project);
    nullable(rev, "run_id", run);
    nullable(rev, "step_id", step);
    nullable(rev, "attempt_id", attempt);
    nullable(rev, "head_id", head);
    nullable(rev, "current_instance", instance);
    nullable(rev, "request_id", request);
    nullable(rev, "binding", binding);
    { json_object *stable = semantic ? plan_canonical(semantic) : json_object_new_null();
        if (!stable && semantic) {
            json_object_put(o); json_object_put(rev); w->partial = true;
            return NULL;
        }
        json_object_object_add(rev, "semantic", stable);
    }
    f_string_add(o, "revision", json_object_to_json_string_ext(rev, JSON_C_TO_STRING_PLAIN));
    json_object_put(rev);
    route(o, !strcmp(kind, "result") || !strcmp(kind, "failure") ? "workflow-evidence" : "workflow-request",
          run, step, attempt, nav);
    json_object_array_add(w->items, o);
    return o;
}
static void
unknown(struct wa *w, const char *reason, const char *run, const char *step, const char *attempt, const char *head, const char *instance, const char *request, const char *binding, json_object * semantic)
{
    w->partial = true;
    add(w, "unknown", reason, run, step, attempt, head, instance, request, binding, "unknown", "inspect recorded workflow evidence", semantic, false);
}
static int
expiry(const char *s)
{
    int64_t         n;
    if (!number(s, &n))
        return 2;
    if (!n)
        return 0;
    return n <= (int64_t) time(NULL) ? 1 : 0;
}
static bool
receipt_ok(json_object *r, const char *attempt, json_object *declarations)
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
        if (!f_name(name) || f_path(artifact_dir, sizeof(artifact_dir), attempt, "artifacts") || !directory(artifact_dir) ||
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
    if (!reg(binding_path) || !git_hash(binding_path, digest) || strcmp(binding, digest)) return false;
    return id(bound_head, "head_") && !strcmp(head, bound_head) &&
        binding_identity_ok(binding_path, bound_head, instance);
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
    if (!number(r->attempts, &r->attempt_number) || r->attempt_number > 11) {
        unknown(w, "invalid_attempt", run, step, NULL, r->head, r->instance, r->rid, r->binding, sem);
        return false;
    }
    snprintf(r->aid, sizeof(r->aid), "attempt-%s", r->attempts);
    return true;
}
static bool
request_open(struct wa_request *r, struct wa *w, const char *run, const char *rd,
             const char *step, const char *sd, json_object *sem)
{
    r->rid = scalar_at(sd, "request-id");
    if (!r->rid || !id(r->rid, "step_")) {
        unknown(w, r->rid ? "malformed_request" : "missing_request", run, step, NULL, NULL, NULL, r->rid, NULL, sem);
        return false;
    }
    if (f_path(r->p, sizeof(r->p), rd, "approvals") || !directory(r->p) ||
        f_path(r->ap, sizeof(r->ap), r->p, r->rid) || !directory(r->ap)) {
        unknown(w, "missing_request", run, step, NULL, NULL, NULL, r->rid, NULL, sem);
        return false;
    }
    r->request_state = scalar_at(r->ap, "step-id");
    if (!r->request_state || strcmp(r->request_state, step)) {
        unknown(w, "request_step_mismatch", run, step, NULL, NULL, NULL, r->rid, NULL, sem);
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
    r->state = scalar_at(sd, "state");
    r->request_state = scalar_at(r->ap, "state");
    if (r->request_state && (!strcmp(r->request_state, "approve") || !strcmp(r->request_state, "reject")) && r->state && strcmp(r->state, "waiting-approval"))
        return false;
    r->head = scalar_at(r->ap, "head");
    r->binding = scalar_at(r->ap, "binding-hash");
    r->expires = scalar_at(r->ap, "expires-at");
    r->message = scalar_at(r->ap, "message");
    r->attempts = scalar_at(sd, "attempts");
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
    if (r->head && !head_resolve(w, r->head, resolved_head, &r->instance)) {
        unknown(w, "approval_binding_unknown", run, step, r->aid, r->head, NULL, r->rid, r->binding, sem);
        return;
    }
    r->bound_head = f_path(r->p, sizeof(r->p), r->ap, "binding.tsv") ? NULL : pair_value(r->p, "head");
    if (r->bound_head) r->bound_instance = head_instance(w, r->bound_head);
    if (!request_binding_ok(r->state, r->request_state, resolved_head, r->instance, r->binding, r->bound_head, r->bound_instance, r->p, r->digest)) {
        unknown(w, "approval_binding_unknown", run, step, r->aid, r->head, r->instance, r->rid, r->binding, sem);
        return;
    }
    free(r->head); r->head = r->bound_head; r->bound_head = NULL;
    f_string_add(sem, "state", r->state); f_string_add(sem, "message", r->message ? r->message : "");
    f_string_add(sem, "expires_at", r->expires ? r->expires : ""); f_string_add(sem, "binding", r->binding);
    ex = expiry(r->expires);
    if (ex == 2) unknown(w, "malformed_expiry", run, step, r->aid, r->head, r->instance, r->rid, r->binding, sem);
    else item = add(w, ex == 1 ? "approval_expired" : "approval", ex == 1 ? "approval_expired" : "approval_pending", run, step, r->aid, r->head, r->instance, r->rid, r->binding, ex == 1 ? "expired" : "fresh", "inspect workflow request", sem, true);
    request_question(item, r);
}
static void
request(struct wa *w, const char *run, const char *rd, const char *step, const char *sd)
{
    struct wa_request r = {0};
    json_object    *sem = json_object_new_object();
    if (!request_collect(&r, w, run, rd, step, sd, sem)) goto done;
    request_bind_and_emit(&r, w, run, step, sem);
done:request_release(&r);
    json_object_put(sem);
}
static void
result_emit(struct wa *w, const char *run, const char *step, const char *aid, const char *subject,
            const char *state, char *head, char *instance, json_object *receipt, json_object *sem)
{
    json_object *item;
    bool identity = id(head, "head_") && id(instance, "instance_");
    f_string_add(sem, "state", state ? state : "");
    json_object_object_add(sem, "output_receipt", json_object_get(receipt));
    f_string_add(sem, "result_subject", subject);
    f_string_add(sem, "identity_provenance", identity ? "recorded" : "not_recorded");
    item = add(w, "result", "result_ready", run, step, aid, head, instance, NULL, NULL,
               "fresh", "inspect workflow evidence", sem, true);
    if (item) {
        json_object_object_add(item, "result_subject", json_object_new_string(subject));
        json_object_object_add(item, "output_receipt", json_object_get(receipt));
        f_string_add(item, "identity_provenance", identity ? "recorded" : "not_recorded");
    }
}
static void
retained_scalar(const char *run, const char *name, json_object *sem)
{
    char *value = scalar_at(run, name);
    if (value) f_string_add(sem, name, value);
    free(value);
}
static void
result_retained_bindings(const char *run, json_object *sem)
{
    static const char *const scalars[] = {"base-commit", "definition-hash", "data-hash",
        "plan-accepted", "plan-deadline", "parallelism", "disk-mb", "max-heads"};
    static const char *const files[] = {"resolved.yml", "graph.tsv", "data.json", "compiled.json"};
    static const char *const fields[] = {"resolved-recipe-sha256", "graph-sha256", "data-sha256", "compiled-sha256"};
    char path[F_PATH], digest[65]; size_t i;
    for (i = 0; i < sizeof(scalars) / sizeof(scalars[0]); i++) retained_scalar(run, scalars[i], sem);
    for (i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        if (snprintf(path, sizeof(path), "%s/%s", run, files[i]) < (int)sizeof(path) &&
            reg(path) && !f_hash(path, digest)) f_string_add(sem, fields[i], digest);
    }
}
static bool
result_files(const char *rd, const char *ap, const char *step, json_object **receipt, json_object **data)
{
    char p[F_PATH];
    json_object *declarations;
    if (f_path(p, sizeof(p), ap, "outputs.json") || !reg(p) ||
        !(*receipt = f_read_json(p, F_LIMIT))) return false;
    if (f_path(p, sizeof(p), rd, "data.json") || !reg(p) ||
        !(*data = f_read_json(p, F_LIMIT))) return false;
    declarations = f_field(f_field(*data, "steps"), step);
    declarations = f_field(declarations, "outputs");
    return receipt_ok(*receipt, ap, declarations);
}
static bool
result_attempt(const char *sd, char ap[F_PATH], char **attempt, char **aid, int64_t *number_out)
{
    *attempt = scalar_at(sd, "authoritative-attempt");
    if (!*attempt || !number(*attempt, number_out) || *number_out < 1 || *number_out > 11 ||
        snprintf(ap, F_PATH, "%s/attempt-%s", sd, *attempt) >= F_PATH) return false;
    *aid = ap + strlen(sd) + 1;
    return true;
}
static void
result_identity(const char *ap, char **head, char **instance)
{
    *head = scalar_at(ap, "head");
    *instance = scalar_at(ap, "instance");
    if (*head && !id(*head, "head_")) { free(*head); *head = NULL; }
    if (*instance && !id(*instance, "instance_")) { free(*instance); *instance = NULL; }
}
/* 1: the step declares outputs, 0: it declares none and its receipt names no
 * files (a spawn or plain exec step has nothing to review), -1: unreadable or
 * inconsistent evidence that must stay an explicit unknown. */
static int
receipt_files_empty(const char *ap)
{
    char p[F_PATH];
    struct stat st;
    json_object *receipt, *files;
    int empty;
    if (f_path(p, sizeof(p), ap, "outputs.json")) return -1;
    if (lstat(p, &st)) return errno == ENOENT ? 0 : -1;
    if (!S_ISREG(st.st_mode) || !(receipt = f_read_json(p, F_LIMIT))) return -1;
    files = f_field(receipt, "files");
    empty = f_number_is(receipt, "schema_version", 1) && json_object_is_type(files, json_type_object) &&
        !json_object_object_length(files) ? 0 : -1;
    json_object_put(receipt);
    return empty;
}
static int
result_declared(const char *rd, const char *ap, const char *step)
{
    char p[F_PATH];
    struct stat st;
    json_object *data = NULL, *outputs;
    int declared;
    if (f_path(p, sizeof(p), rd, "data.json")) return -1;
    if (lstat(p, &st)) {
        if (errno != ENOENT) return -1;
    } else if (!S_ISREG(st.st_mode) || !(data = f_read_json(p, F_LIMIT))) return -1;
    outputs = f_field(f_field(f_field(data, "steps"), step), "outputs");
    if (json_object_is_type(outputs, json_type_object) && json_object_object_length(outputs)) declared = 1;
    else if (outputs && !json_object_is_type(outputs, json_type_object)) declared = -1;
    else declared = receipt_files_empty(ap) ? -1 : 0;
    json_object_put(data);
    return declared;
}
static void
result(struct wa *w, const char *run, const char *rd, const char *step, const char *sd)
{
    char            p[F_PATH], ap[F_PATH], *attempt = NULL, *state = NULL, *aid;
    int64_t         n;
    json_object    *receipt = NULL, *sem = json_object_new_object(), *data = NULL;
    char           *head = NULL, *instance = NULL;
    if (!result_attempt(sd, ap, &attempt, &aid, &n)) {
        unknown(w, "missing_authoritative_attempt", run, step, NULL, NULL, NULL, NULL, NULL, sem);
        goto done;
    }
    if (!directory(ap)) {
        unknown(w, "missing_attempt", run, step, aid, NULL, NULL, NULL, NULL, sem);
        goto done;
    }
    if (!result_declared(rd, ap, step)) goto done;
    if (f_path(p, sizeof(p), rd, "retention.json")) {
        unknown(w, "path_unavailable", run, step, aid, NULL, NULL, NULL, NULL, sem);
        goto done;
    }
    if (reg(p) || access(p, F_OK) == 0) {
        unknown(w, "retention_expired", run, step, aid, NULL, NULL, NULL, NULL, sem);
        goto done;
    } if (!result_files(rd, ap, step, &receipt, &data)) {
        unknown(w, "result_binding_unknown", run, step, aid, NULL, NULL, NULL, NULL, sem);
        goto done;
    }
    state = scalar_at(sd, "state");
    result_identity(ap, &head, &instance);
    result_retained_bindings(rd, sem);
    result_emit(w, run, step, aid, ap + strlen(rd) + 1, state, head, instance, receipt, sem);
done:free(attempt);
    free(state);
    free(head);
    free(instance);
    json_object_put(receipt);
    json_object_put(data);
    json_object_put(sem);
}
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
    char *text = scalar_at(rd, "created-at");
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
static bool
state_live(const char *state)
{
    return state && strcmp(state, "succeeded") && strcmp(state, "failed") && strcmp(state, "cancelled");
}
static void
index_run(struct wa *w, const char *run, const char *rd)
{
    struct wa_run *r;
    char *state;
    size_t length = strlen(run);
    if (w->indexed >= WA_INDEX || length >= sizeof(w->index[0].id)) return;
    r = &w->index[w->indexed++];
    memcpy(r->id, run, length + 1U);
    r->workflow = scalar_at(rd, "workflow-id");
    r->planning = scalar_at(rd, "planning-head");
    r->created = created_at(rd);
    state = scalar_at(rd, "state");
    r->succeeded = state && !strcmp(state, "succeeded");
    r->live = state_live(state);
    free(state);
}
static void
index_release(struct wa *w)
{
    for (size_t i = 0; i < w->indexed; i++) {
        free(w->index[i].workflow); free(w->index[i].planning); free(w->index[i].created);
    }
    w->indexed = 0;
}
static bool
superseded(const struct wa *w, const char *run, const char *rd)
{
    char *workflow = scalar_at(rd, "workflow-id"), *planning = scalar_at(rd, "planning-head"), *created = created_at(rd);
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
    if (f_path(path, sizeof(path), rd, "compiled.json") || !reg(path) || !(compiled = plan_read(path))) return;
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
    char *attempts = scalar_at(sd, "attempts");
    int64_t n = 0;
    bool ok = attempts && number(attempts, &n) && n >= 1 && n <= 11 &&
        snprintf(aid, 32, "attempt-%s", attempts) < 32 && !f_path(ap, F_PATH, sd, aid) && directory(ap);
    free(attempts);
    if (!ok) aid[0] = 0;
    return ok;
}
static void
failure_evidence(const char *ap, json_object *sem)
{
    static const char *const names[] = {"exit-code", "failure-class", "completed-at"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) retained_scalar(ap, names[i], sem);
}
static void
failure_emit(struct wa *w, const char *run, const char *step, const char *aid, const char *reason,
             char *head, char *instance, json_object *sem, json_object *requirements)
{
    json_object *item = add(w, "failure", reason, run, step, aid, head, instance, NULL, NULL, "fresh",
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
static void
failure(struct wa *w, const char *run, const char *rd, const char *step, const char *sd, const char *state)
{
    char ap[F_PATH], aid[32];
    char *head = NULL, *instance = NULL, *run_state = scalar_at(rd, "state");
    json_object *sem = json_object_new_object(), *checks = json_object_new_array(), *requirements = json_object_new_array();
    if (failure_attempt(sd, aid, ap)) {
        result_identity(ap, &head, &instance);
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
static void
run_failure(struct wa *w, const char *run, const char *rd)
{
    char *state = scalar_at(rd, "state");
    json_object *sem, *none;
    if (!state || (strcmp(state, "failed") && strcmp(state, "recovery-required"))) { free(state); return; }
    sem = json_object_new_object(); none = json_object_new_array();
    f_string_add(sem, "run_state", state);
    failure_emit(w, run, NULL, NULL, strcmp(state, "failed") ? "run_recovery_required" : "run_failed",
                 NULL, NULL, sem, none);
    json_object_put(none); json_object_put(sem); free(state);
}
static bool
step_failed(const char *state)
{
    return state && (!strcmp(state, "failed") || !strcmp(state, "recovery-required"));
}
static void
run_step(struct wa *w, const char *run, const char *rd, const char *name, const char *sd, bool resolved)
{
    char p[F_PATH], *s;
    s = scalar_at(sd, "state");
    if (!resolved && step_failed(s)) failure(w, run, rd, name, sd, s);
    if (f_path(p, sizeof(p), sd, "request-id")) {
        unknown(w, "path_unavailable", run, name, NULL, NULL, NULL, NULL, NULL, NULL);
        free(s);
        return;
    }
    if (reg(p)) request(w, run, rd, name, sd);
    else if (s && !strcmp(s, "waiting-approval")) unknown(w, "missing_request", run, name, NULL, NULL, NULL, NULL, NULL, NULL);
    if (s && !strcmp(s, "succeeded")) result(w, run, rd, name, sd);
    free(s);
}
static void
run_steps(struct wa *w, const char *run, const char *rd, const char *sp, DIR *d, bool resolved)
{
    char            sd[F_PATH];
    struct dirent  *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || !f_name(e->d_name))
            continue;
        if (w->steps >= WA_STEPS) {
            w->truncated = true;
            w->partial = true;
            break;
        }
        w->steps++;
        if (f_path(sd, sizeof(sd), sp, e->d_name) || !directory(sd))
            continue;
        run_step(w, run, rd, e->d_name, sd, resolved);
    }
}
static void
run_one(struct wa *w, const char *run, const char *rd)
{
    char            sp[F_PATH];
    DIR            *d;
    size_t          failures = w->failures;
    bool            resolved;
    if (w->runs >= WA_RUNS) {
        w->truncated = true;
        w->partial = true;
        return;
    }
    w->runs++;
    free(w->label);
    w->label = scalar_at(rd, "workflow-id");
    if (w->label && !f_name(w->label)) { free(w->label); w->label = NULL; }
    if (!directory(rd) || f_path(sp, sizeof(sp), rd, "steps") || !directory(sp) || !(d = opendir(sp))) {
        unknown(w, "missing_steps", run, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        return;
    }
    resolved = superseded(w, run, rd);
    run_steps(w, run, rd, sp, d, resolved);
    closedir(d);
    if (!resolved && failures == w->failures && !w->truncated) run_failure(w, run, rd);
}
static json_object    *
attention_open(struct wa *w, const char *project, char runs[F_PATH], DIR **dir)
{
    char projects[F_PATH], project_dir[F_PATH], workflows[F_PATH];
    if (f_copy(w->root, sizeof(w->root), f_state_root()) || f_path(projects, sizeof(projects), w->root, "projects") || !directory(projects) ||
        f_path(project_dir, sizeof(project_dir), projects, project) || !directory(project_dir) ||
        f_path(workflows, sizeof(workflows), project_dir, "workflows") ||
        f_path(runs, F_PATH, workflows, "runs"))
        return f_error("workflow attention", "not_initialized", "workflow run storage is unavailable");
    /* A registered project that has never recorded a run has no run
     * storage yet: that is an exact, empty list, not an unavailable one. */
    if (absent(workflows) || (directory(workflows) && absent(runs))) return NULL;
    if (!directory(workflows) || !directory(runs) || !(*dir = opendir(runs)))
        return f_error("workflow attention", "not_initialized", "workflow run storage is unavailable");
    return NULL;
}
/* The run directories in runs, live ones first, then the last changed: the
 * bound on the index leaves out old finished runs. */
static int
later_change(const void *left, const void *right)
{
    const struct wa_entry *a = left, *b = right;
    if (a->live != b->live) return a->live ? -1 : 1;
    if (a->changed != b->changed) return a->changed < b->changed ? 1 : -1;
    return strcmp(a->id, b->id);
}
/* In nanoseconds: many runs can change within one second. */
static int64_t
changed_at(const struct stat *st)
{
#ifdef __APPLE__
    return (int64_t) st->st_mtimespec.tv_sec * 1000000000 + st->st_mtimespec.tv_nsec;
#else
    return (int64_t) st->st_mtim.tv_sec * 1000000000 + st->st_mtim.tv_nsec;
#endif
}
static struct wa_entry *
attention_entries(const char *runs, DIR *dir, size_t *count)
{
    char p[F_PATH], *state; struct dirent *e; struct stat st;
    struct wa_entry *entries = NULL; size_t capacity = 0;
    while ((e = readdir(dir))) {
        if (!id(e->d_name, "run_") || strlen(e->d_name) >= sizeof(entries->id) ||
            f_path(p, sizeof(p), runs, e->d_name) || lstat(p, &st) || !S_ISDIR(st.st_mode)) continue;
        if (*count == capacity) {
            struct wa_entry *grown = realloc(entries, (capacity = capacity ? capacity * 2 : 64) * sizeof(*entries));
            if (!grown) break;
            entries = grown;
        }
        (void)f_copy(entries[*count].id, sizeof(entries->id), e->d_name);
        state = scalar_at(p, "state");
        entries[*count].live = state_live(state);
        free(state);
        entries[(*count)++].changed = changed_at(&st);
    }
    if (*count) qsort(entries, *count, sizeof(*entries), later_change);
    return entries;
}
/* Runs that still go or wait come first, then the newest: the bound on runs
 * leaves out old finished ones. */
static int
more_urgent(const void *left, const void *right)
{
    const struct wa_run *a = left, *b = right;
    int order = strcmp(b->created ? b->created : "", a->created ? a->created : "");
    if (a->live != b->live) return a->live ? -1 : 1;
    return order ? order : strcmp(a->id, b->id);
}
static void
attention_scan(struct wa *w, const char *runs, DIR *dir)
{
    char p[F_PATH]; size_t count = 0;
    struct wa_entry *entries = attention_entries(runs, dir, &count);
    for (size_t i = 0; i < count; i++)
        if (!f_path(p, sizeof(p), runs, entries[i].id)) index_run(w, entries[i].id, p);
    free(entries);
    if (w->indexed) qsort(w->index, w->indexed, sizeof(w->index[0]), more_urgent);
    for (size_t i = 0; i < w->indexed && !w->truncated; i++)
        if (!f_path(p, sizeof(p), runs, w->index[i].id)) run_one(w, w->index[i].id, p);
}
json_object    *
wd_attention(const char *project)
{
    struct wa       w = {0};
    char            runs[F_PATH];
    DIR            *d = NULL;
    json_object    *data, *counts;
    if (!id(project, "project_")) return f_error("workflow attention", "invalid_project", "project identity is invalid");
    w.project = project;
    { json_object *error = attention_open(&w, project, runs, &d); if (error) return error; }
    w.items = json_object_new_array();
    if (d) { attention_scan(&w, runs, d); closedir(d); }
    index_release(&w);
    free(w.label);
    data = json_object_new_object();
    json_object_object_add(data, "snapshot_schema_version", json_object_new_int(1));
    json_object_object_add(data, "items", w.items);
    json_object_object_add(data, "partial", json_object_new_boolean(w.partial));
    json_object_object_add(data, "truncated", json_object_new_boolean(w.truncated));
    counts = json_object_new_object();
    json_object_object_add(counts, "runs", json_object_new_int64((int64_t) w.runs));
    json_object_object_add(counts, "steps", json_object_new_int64((int64_t) w.steps));
    json_object_object_add(counts, "items", json_object_new_int64((int64_t) json_object_array_length(w.items)));
    json_object_object_add(data, "counts", counts);
    return f_success("workflow attention", data);
}
