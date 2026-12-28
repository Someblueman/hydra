#ifndef HYDRA_FLEET_EXEC_EXEC_H
#define HYDRA_FLEET_EXEC_EXEC_H
#include "fleet/fleet.h"
#include "fleet/state/heads.h"
#include "hydra_text.h"
#include <stdint.h>

/* hydra exec runs a command, or a headless agent, in the worktrees of heads.
 * A process of its own looks after each head: it waits for a place on this
 * computer, runs the command and keeps the record of it in
 * projects/P/exec/RUN/HEAD, which the control centre reads meanwhile. */

/* A head that a command can work on. */
struct exec_head { struct f_head head; char instance[64], worktree[F_PATH], *branch; };
/* Finds one by its branch; says why not. Free branch either way. */
HYDRA_MUST_USE bool exec_head_load(struct exec_head *found, const struct f_heads *heads, const char *branch);

struct exec_run {
    char project[64], id[64], directory[F_PATH];
    struct exec_head *heads; size_t count;
    char **argv;
    bool agent;                      /* argv is hydra-fleet, which looks after the agent itself */
    int64_t jobs, timeout, most;     /* seconds, or 0; bytes kept of each output */
};
/* The heads a user asked for: names, a group, all, or else the current one. */
struct exec_choice { char **branches; size_t count; const char *group; bool all; };
HYDRA_MUST_USE bool exec_choose(struct exec_run *run, const struct exec_choice *choice);
/* Runs argv in every head, at most jobs at once. False when it was stopped. */
HYDRA_MUST_USE bool exec_run_all(const struct exec_run *run);
/* What the process of one head does. */
void exec_look_after(const struct exec_run *run, const struct exec_head *head);

/* Reads the rest of a stream, without NUL and the newlines at its end; to free,
 * or NULL. */
char *exec_output(FILE *from);

int exec_command(int argc, char **argv);
/* What a head changed since its base, and where it came from. */
int diff_command(int argc, char **argv);
int review_command(int argc, char **argv);
int provenance_command(int argc, char **argv);
#endif
