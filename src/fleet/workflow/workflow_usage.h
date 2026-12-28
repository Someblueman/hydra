#ifndef HYDRA_WORKFLOW_USAGE_H
#define HYDRA_WORKFLOW_USAGE_H
#include "fleet/support/json.h"
#include "hydra_text.h"
/* Adds one bounded "usage" row per step of a recorded run whose latest
 * attempt delegated to a headless agent: profile, executable version, model,
 * effort and token counts, "-" where the receipt records nothing. Read-only;
 * run is a borrowed run directory beneath projects/<id>/workflows/runs.
 * False when it has no readable steps. */
bool wu_usage_rows(const char *run, struct hydra_text *out);
/* One tab and one field of a statistics row, "-" when the value is absent or
 * negative: a text, or the token count or cost (in millionths) of a usage object. */
void wu_text(struct hydra_text *out, const char *value);
void wu_count(struct hydra_text *out, json_object *usage, const char *key);
void wu_cost(struct hydra_text *out, json_object *usage);
/* Prints rows and frees them; the exit status of a command that does so. */
int wu_print(struct hydra_text *rows);
#endif
