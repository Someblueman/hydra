#ifndef HYDRA_FLEET_SUPPORT_ANSWER_H
#define HYDRA_FLEET_SUPPORT_ANSWER_H
#include <stdbool.h>

/* Answers of commands that came from the shell. Their exact bytes are public
 * (docs/CONTRACTS.md), so they are printed part by part and not by the JSON
 * library, which spaces them differently. */
void f_print_json(const char *text);         /* a JSON string */
void f_print_json_or_null(const char *text); /* null for "" */
/* Says why a command did nothing and what to do next, on standard error or as
 * a JSON answer, and returns its exit status 1. */
int f_refuse(bool json, const char *command, const char *code, const char *message, const char *recovery);
/* Whether --json or -j is among the arguments before "--". */
bool f_json_requested(int argc, char **argv);
/* Refuses an argument that the command does not know. */
int f_refuse_argument(bool json, const char *command, const char *argument, const char *recovery);
#endif
