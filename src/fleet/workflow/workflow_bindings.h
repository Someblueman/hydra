#ifndef HYDRA_WORKFLOW_BINDINGS_H
#define HYDRA_WORKFLOW_BINDINGS_H
#include "hydra_text.h"
#include <stdbool.h>

/* Whether a run still is what was started: the same project, base commit and
 * definition, the graph that definition gives, and its data, plan and remote
 * tasks unchanged. */
HYDRA_MUST_USE bool wb_match(const char *run);
/* The same for the shell: workflow-bindings <run-dir>. */
int bindings_command(int argc, char **argv);
/* What the strict parser of workflow files makes of one, to free, or NULL.
 * mode is "normalized", "runtime" or "data". */
char *wb_parse(const char *file, const char *mode);
/* The names git gives to files, in their order, or to a text. */
#define WB_DIGEST 72
HYDRA_MUST_USE bool wb_digests(char *const paths[], size_t count, char (*digests)[WB_DIGEST]);
HYDRA_MUST_USE bool wb_text_digest(const char *text, char digest[WB_DIGEST]);
#endif
