#ifndef HYDRA_FLEET_SUPPORT_CALLER_H
#define HYDRA_FLEET_SUPPORT_CALLER_H
#include "fleet/fleet.h"
#include "hydra_text.h"
#include <stdint.h>
#include <sys/types.h>

/* What the actions of one command (hydra pool, hydra schedule) share: how to
 * answer, how to read options, and the project they work on. */
struct f_caller {
    const char *command;                 /* "pool" */
    bool json, quiet;                    /* how to refuse; quiet says nothing */
    char project[64], records[F_PATH];   /* the project and its state directory */
    char repository[F_PATH];
};
/* Says why nothing was done; always false. */
bool f_say_no(const struct f_caller *caller, const char *code, const char *recovery, const char *format, ...) HYDRA_PRINTF(4, 5);
/* A record could not be read or saved; always false. */
bool f_say_failed(const struct f_caller *caller);
/* Prints the start of a JSON answer up to its data; "}" ends it. */
void f_say_data(const struct f_caller *caller, const char *action);

/* Refuses to do what only the user does ("answer a run's question") inside an
 * agent's head or a step of a run, unless HYDRA_PLAN_ALLOW_AGENT=1. It stops an
 * obedient agent, and is no security boundary (lib/workflow_plan.sh has the
 * same for commands that are still shell). */
HYDRA_MUST_USE bool f_by_user(const struct f_caller *caller, const char *action, const char *next);

/* Whether --json or -j is among the words. */
bool f_wants_json(int argc, char **argv);
/* Takes --json and -j out of the words before "--". */
void f_caller_json(struct f_caller *caller, int *argc, char **argv);
/* An option: a text, a number between least and most, or a flag that is there
 * or not. words, unless NULL, are the only texts it takes. A list ends with an
 * option without a name. */
struct f_option { const char *name; const char **text; int64_t *number; bool *flag; int64_t least, most; const char *const *words; };
/* Reads the option at argv[0]; how many words that was, or 0 when it refused. */
HYDRA_MUST_USE int f_option_take(const struct f_caller *caller, const struct f_option *options, int argc, char **argv);
/* Takes the options out of the words, where they stand between the others;
 * what follows "--" is no option. */
HYDRA_MUST_USE bool f_options_among(const struct f_caller *caller, const struct f_option *options, int *argc, char **argv);
/* Reads options up to the end or "--"; *used is how many words that was. */
HYDRA_MUST_USE bool f_options_until(const struct f_caller *caller, const struct f_option *options, int argc, char **argv, int *used);
/* The same for an action that takes nothing else. */
HYDRA_MUST_USE bool f_options(const struct f_caller *caller, const struct f_option *options, int argc, char **argv);

/* A name for a record that is a directory of its own, such as a pool. */
#define F_RECORD_NAME 65
bool f_record_name(const char *name);
/* Finds the project of the working directory; refuses outside one. */
HYDRA_MUST_USE bool f_caller_project(struct f_caller *caller);
/* The lock <kind>_<project>_<name>, which the shell knows by the same name.
 * These records have many users, so it is waited for longer than others. */
HYDRA_MUST_USE bool f_caller_lock(const struct f_caller *caller, const char *kind, const char *name);
void f_caller_unlock(const struct f_caller *caller, const char *kind, const char *name);

/* Runs hydra in the repository; its output is in *answer, to free, when it
 * succeeded, and is passed on when it failed. */
HYDRA_MUST_USE bool f_caller_hydra(const struct f_caller *caller, const char *const arguments[], char **answer);
/* The file of a workflow that the project trusts, to free, or NULL. */
char *f_caller_workflow(const struct f_caller *caller, const char *name);
/* Starts argv in the repository, with its output in directory/stdout and
 * directory/stderr. -1 when it could not be started. */
pid_t f_caller_start(const struct f_caller *caller, char *const argv[], const char *directory);
/* The exit status of a child that ended as waitpid says. */
int f_exit_code(int status);
#endif
