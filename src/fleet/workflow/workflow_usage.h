#ifndef HYDRA_WORKFLOW_USAGE_H
#define HYDRA_WORKFLOW_USAGE_H
#include "fleet/support/json.h"
/* Print one bounded "usage" row per step of a recorded run whose latest
 * attempt delegated to a headless agent: profile, executable version, model,
 * effort and token counts, "-" where the receipt records nothing. Read-only;
 * run is a borrowed run directory beneath projects/<id>/workflows/runs. */
int wu_usage_tsv(const char *run);
/* One tab and one field of a statistics row, "-" when the value is absent or
 * negative: a text, or the token count or cost (in millionths) of a usage object. */
void wu_text(const char *value);
void wu_count(json_object *usage, const char *key);
void wu_cost(json_object *usage);
#endif
