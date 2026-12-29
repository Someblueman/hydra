#ifndef HYDRA_FLEET_WORKFLOW_WORKFLOW_ATTENTION_INTERNAL_H
#define HYDRA_FLEET_WORKFLOW_WORKFLOW_ATTENTION_INTERNAL_H
#include "fleet/support/json.h"
#include "fleet/workflow/workflow_attention.h"
#include <stdbool.h>
#include <time.h>

/* What the readers of attention share: the read itself, and the values they
 * take from records. */

#define WA_INDEX 256U

/* What decides whether a failed run still needs the user: a later run of the
 * same workflow from the same planning head that succeeded resolves it. */
struct wa_run {
    char            id[96];
    char           *workflow, *planning, *created;
    bool            succeeded, live;
};

struct wa {
    json_object    *items;
    const char     *project;
    char           *label;
    char            root[F_PATH];
    size_t          runs, steps, failures, indexed;
    bool            partial, truncated;
    struct wa_run   index[WA_INDEX];
};

bool wa_id(const char *s, const char *prefix);
bool wa_reg(const char *p);
bool wa_directory(const char *p);
char *wa_scalar_at(const char *directory, const char *name);
bool wa_number(const char *s, int64_t * out);
bool wa_binding_identity_ok(const char *p, const char *head, const char *instance);
char *wa_pair_value(const char *p, const char *key);
bool wa_git_hash(const char *path, char digest[65]);
char *wa_head_instance(struct wa *w, const char *head);
bool wa_head_resolve(struct wa *w, const char *requested, char resolved[F_PATH], char **instance_out);
json_object *wa_add(struct wa *w, const char *kind, const char *reason, const char *run, const char *step, const char *attempt, const char *head, const char *instance, const char *request, const char *binding, const char *fresh, const char *next, json_object * semantic, bool nav);
void wa_unknown(struct wa *w, const char *reason, const char *run, const char *step, const char *attempt, const char *head, const char *instance, const char *request, const char *binding, json_object * semantic);
bool wa_receipt_ok(json_object *r, const char *attempt, json_object *declarations);
void wa_request(struct wa *w, const char *run, const char *rd, const char *step, const char *sd);
void wa_retained_scalar(const char *run, const char *name, json_object *sem);
void wa_result_identity(const char *ap, char **head, char **instance);
void wa_result(struct wa *w, const char *run, const char *rd, const char *step, const char *sd);
bool wa_state_live(const char *state);
void wa_index_run(struct wa *w, const char *run, const char *rd);
void wa_index_release(struct wa *w);
bool wa_superseded(const struct wa *w, const char *run, const char *rd);
void wa_failure(struct wa *w, const char *run, const char *rd, const char *step, const char *sd, const char *state);
void wa_run_failure(struct wa *w, const char *run, const char *rd);
bool wa_step_failed(const char *state);

#endif
