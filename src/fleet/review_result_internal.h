#ifndef HYDRA_FLEET_REVIEW_RESULT_INTERNAL_H
#define HYDRA_FLEET_REVIEW_RESULT_INTERNAL_H
#include "fleet/support/json.h"
#include <stdbool.h>

/* What the parts of the review reader share (review_result.c,
 * review_result_checks.c and review_result_changes.c). */

/* Every excerpt is bounded independently; the framed review caps the total. */
#define RR_TEXT 4096U
#define RR_LOG (256U * 1024U)
#define RR_DIFF (96U * 1024U)
#define RR_DIFF_LINES 1500U
#define RR_COMMITS 50U
#define RR_FILES 200U
#define RR_SUMMARY 12U

struct rr {
    const char *run, *project;
    json_object *plan, *delivery;
    char repo[F_PATH];
};

char *review_bounded_text(const char *path, size_t limit, size_t *total);
bool review_epoch_at(const char *directory, const char *name, long long *out);
void review_copy_text_field(json_object *out, const char *key, const char *value);
bool review_attempt_dir(const struct rr *r, const char *step, char out[F_PATH]);
json_object *review_deliverables(const struct rr *r);
json_object *review_requirements(const struct rr *r);
json_object *review_checks_detail(const struct rr *r);
const char *review_changes_branch(const struct rr *r);
json_object *review_changes(const struct rr *r);

#endif
