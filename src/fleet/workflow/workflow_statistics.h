#ifndef HYDRA_FLEET_WORKFLOW_STATISTICS_H
#define HYDRA_FLEET_WORKFLOW_STATISTICS_H
#include "hydra_text.h"
#include <stddef.h>
/* The R, S, U, T and X rows of the runs in a directory, for hydra workflow
 * statistics-data (schema in docs/CONTRACTS.md), and how many runs and steps
 * they show: at most 128 runs in ID order, 128 steps a run and 1024 in all.
 * False only without memory. */
HYDRA_MUST_USE bool ws_statistics_rows(const char *runs, struct hydra_text *out, size_t *count, size_t *steps);
#endif
