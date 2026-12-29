#include "fleet/support/process.h"
#include "fleet/workflow/workflow_attention_internal.h"
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Results of tasks that wait for a review. */
static void
result_emit(struct wa *w, const char *run, const char *step, const char *aid, const char *subject,
            const char *state, char *head, char *instance, json_object *receipt, json_object *sem)
{
    json_object *item;
    bool identity = wa_id(head, "head_") && wa_id(instance, "instance_");
    f_string_add(sem, "state", state ? state : "");
    json_object_object_add(sem, "output_receipt", json_object_get(receipt));
    f_string_add(sem, "result_subject", subject);
    f_string_add(sem, "identity_provenance", identity ? "recorded" : "not_recorded");
    item = wa_add(w, "result", "result_ready", run, step, aid, head, instance, NULL, NULL,
               "fresh", "inspect workflow evidence", sem, true);
    if (item) {
        json_object_object_add(item, "result_subject", json_object_new_string(subject));
        json_object_object_add(item, "output_receipt", json_object_get(receipt));
        f_string_add(item, "identity_provenance", identity ? "recorded" : "not_recorded");
    }
}
void
wa_retained_scalar(const char *run, const char *name, json_object *sem)
{
    char *value = wa_scalar_at(run, name);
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
    for (i = 0; i < sizeof(scalars) / sizeof(scalars[0]); i++) wa_retained_scalar(run, scalars[i], sem);
    for (i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        if (snprintf(path, sizeof(path), "%s/%s", run, files[i]) < (int)sizeof(path) &&
            wa_reg(path) && !f_hash(path, digest)) f_string_add(sem, fields[i], digest);
    }
}
static bool
result_files(const char *rd, const char *ap, const char *step, json_object **receipt, json_object **data)
{
    char p[F_PATH];
    json_object *declarations;
    if (f_path(p, sizeof(p), ap, "outputs.json") || !wa_reg(p) ||
        !(*receipt = f_read_json(p, F_LIMIT))) return false;
    if (f_path(p, sizeof(p), rd, "data.json") || !wa_reg(p) ||
        !(*data = f_read_json(p, F_LIMIT))) return false;
    declarations = f_field(f_field(*data, "steps"), step);
    declarations = f_field(declarations, "outputs");
    return wa_receipt_ok(*receipt, ap, declarations);
}
static bool
result_attempt(const char *sd, char ap[F_PATH], char **attempt, char **aid, int64_t *number_out)
{
    *attempt = wa_scalar_at(sd, "authoritative-attempt");
    if (!*attempt || !wa_number(*attempt, number_out) || *number_out < 1 || *number_out > 11 ||
        snprintf(ap, F_PATH, "%s/attempt-%s", sd, *attempt) >= F_PATH) return false;
    *aid = ap + strlen(sd) + 1;
    return true;
}
void
wa_result_identity(const char *ap, char **head, char **instance)
{
    *head = wa_scalar_at(ap, "head");
    *instance = wa_scalar_at(ap, "instance");
    if (*head && !wa_id(*head, "head_")) { free(*head); *head = NULL; }
    if (*instance && !wa_id(*instance, "instance_")) { free(*instance); *instance = NULL; }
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
void
wa_result(struct wa *w, const char *run, const char *rd, const char *step, const char *sd)
{
    char            p[F_PATH], ap[F_PATH], *attempt = NULL, *state = NULL, *aid;
    int64_t         n;
    json_object    *receipt = NULL, *sem = json_object_new_object(), *data = NULL;
    char           *head = NULL, *instance = NULL;
    if (!result_attempt(sd, ap, &attempt, &aid, &n)) {
        wa_unknown(w, "missing_authoritative_attempt", run, step, NULL, NULL, NULL, NULL, NULL, sem);
        goto done;
    }
    if (!wa_directory(ap)) {
        wa_unknown(w, "missing_attempt", run, step, aid, NULL, NULL, NULL, NULL, sem);
        goto done;
    }
    if (!result_declared(rd, ap, step)) goto done;
    if (f_path(p, sizeof(p), rd, "retention.json")) {
        wa_unknown(w, "path_unavailable", run, step, aid, NULL, NULL, NULL, NULL, sem);
        goto done;
    }
    if (wa_reg(p) || access(p, F_OK) == 0) {
        wa_unknown(w, "retention_expired", run, step, aid, NULL, NULL, NULL, NULL, sem);
        goto done;
    } if (!result_files(rd, ap, step, &receipt, &data)) {
        wa_unknown(w, "result_binding_unknown", run, step, aid, NULL, NULL, NULL, NULL, sem);
        goto done;
    }
    state = wa_scalar_at(sd, "state");
    wa_result_identity(ap, &head, &instance);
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
