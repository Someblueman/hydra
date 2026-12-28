#ifndef HYDRA_FLEET_CLAIMS_H
#define HYDRA_FLEET_CLAIMS_H
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/caller.h"

/* What keeps heads that work side by side apart: claims on paths, the paths a
 * head is meant to change, what two heads both change, and the ports and names
 * that only one can have. All of it informs; none of it locks files. */

/* The head that a command is about. */
struct subject { struct f_caller by; const char *branch; struct f_head head; char worktree[F_PATH], base[256]; };
/* Finds it; says why not. */
HYDRA_MUST_USE bool subject_load(struct subject *subject, const char *branch);
/* Reads "<action> <head>", which has to be there, with the actions to name. */
HYDRA_MUST_USE bool subject_words(struct subject *subject, int argc, char **argv, const char *actions);
/* A shell pattern for paths of the repository. */
bool path_pattern(const char *text);
/* Letters, digits, ".", "_" and "-". */
bool plain_name(const char *text);
/* The files that differ from the base, untracked ones too, in byte order. */
HYDRA_MUST_USE bool changed_files(struct f_names *files, const struct subject *subject);
/* Adds a name; names in order, each once. */
HYDRA_MUST_USE bool names_add(struct f_names *names, const char *name);
void names_order(struct f_names *names);
/* Reads names that a NUL ends. */
HYDRA_MUST_USE bool names_read(struct f_names *names, FILE *from);

int claim_command(int argc, char **argv);
int scope_command(int argc, char **argv);
int collision_command(int argc, char **argv);
int resource_command(int argc, char **argv);
#endif
