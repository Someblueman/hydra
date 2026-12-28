#ifndef HYDRA_FLEET_WORKFLOW_STATISTICS_H
#define HYDRA_FLEET_WORKFLOW_STATISTICS_H
/* `workflow-task statistics-tsv <runs-directory>`: what `hydra workflow
 * statistics-data` prints after its header (schema in docs/CONTRACTS.md). The
 * R, S, U, T and X rows of the runs, then the rows on standard input (H and
 * K, from lib/workflow_statistics.sh), then the Z row with the counts.
 * Read-only: at most 128 runs in ID order, 128 steps a run and 1024 in all. */
int ws_statistics_tsv(const char *runs);
#endif
