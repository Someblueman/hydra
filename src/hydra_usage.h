#ifndef HYDRA_USAGE_H
#define HYDRA_USAGE_H

#include <stdbool.h>
#include <stdio.h>

/* What coding agents write about the tokens they used and the limits of the
 * account they run under. Only numbers and times are read out; nothing of a
 * conversation is printed or kept.
 *
 * hydra_usage_agent reads session files, one JSON value a line:
 *   claude  transcripts of Claude Code; an answer stands on several lines with
 *           one message ID, of which the last has its final counts
 *   codex   rollouts of Codex, whose counts are running totals; only files of
 *           sessions in the directory `cwd` count
 * What was used before `since` (seconds since the epoch) is left out. Prints
 *   D <hour, epoch> <input> <cached input> <output>
 *   L <observed, epoch> <window minutes> <percent used> <resets, epoch>
 * Input includes the cached part. L rows are the newest limits seen, one per
 * window; Claude Code gives them only to its status line, which
 * hydra_usage_status reads from `in`. Both return 0, or 1 after an error. */
int hydra_usage_agent(const char *agent, unsigned long long since, const char *cwd, char *const *files, int count,
                      FILE *out, FILE *err);
int hydra_usage_status(FILE *in, unsigned long long now, FILE *out);
/* Reads L rows of several reports and prints one per window: that of the window
 * that ends last, with the most used. */
int hydra_usage_merge(FILE *in, FILE *out);
/* The status line command of the first of these Claude Code settings files that
 * sets one, or, with options, its other settings as the end of a JSON object. */
int hydra_usage_status_line(bool options, char *const *files, int count, FILE *out);

#endif
