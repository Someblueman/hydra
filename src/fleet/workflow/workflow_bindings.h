#ifndef HYDRA_WORKFLOW_BINDINGS_H
#define HYDRA_WORKFLOW_BINDINGS_H
#include "hydra_text.h"
#include <stdbool.h>

/* Whether a run still is what was started: the same project, base commit and
 * definition, the graph that definition gives, and its data, plan and remote
 * tasks unchanged. */
HYDRA_MUST_USE bool wb_match(const char *run);
/* Whether steps of the run are tasks on other computers. */
bool wb_has_tasks(const char *run);
/* wb_match for the shell: workflow-bindings <run-dir>. */
int bindings_command(int argc, char **argv);
/* The names git gives to files, in their order, or to a text. filters: as they
 * would be committed, with line ends converted where git is told to. */
#define WB_DIGEST 72
HYDRA_MUST_USE bool wb_digests(char *const paths[], size_t count, bool filters, char (*digests)[WB_DIGEST]);
HYDRA_MUST_USE bool wb_text_digest(const char *text, char digest[WB_DIGEST]);
#endif
