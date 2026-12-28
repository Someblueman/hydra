#ifndef HYDRA_FLEET_HEAD_SPAWN_H
#define HYDRA_FLEET_HEAD_SPAWN_H
#include "fleet/head/start.h"
#include "hydra_text.h"

/* hydra spawn: a new branch or an old one gets a worktree, a record and a
 * terminal with an agent. */

/* What the user asked for. "" stands for nothing. */
struct spawn_wish {
    const char *branch, *layout, *group, *after, *pull_request, *template, *task, *policy, *scopes;
    bool headless;
    struct profile profile;
};
/* Waits for the heads named in after and for a place, and starts the head.
 * False after saying why not; then nothing of it is left but, if it was
 * recorded already, its record. */
HYDRA_MUST_USE bool spawn_head(const struct spawn_wish *wish, struct start *start);
/* What spawn_head would do (--dry-run). */
HYDRA_MUST_USE bool spawn_preview(const struct spawn_wish *wish);

/* A list of texts, each to free. */
struct words { char **at; size_t count; bool failed; };
void words_add(struct words *words, const char *word, size_t length);
void words_free(struct words *words);

/* --- setup.c: what the settings of a repository or the user say --- */

/* The settings are in .hydra of the worktree, else of the repository, else the
 * user's own in HYDRA_HOME. A repository's count only while they are trusted. */
struct settings { char path[F_PATH]; const char *root; };   /* root is "" for the user's own */
/* The directory; false when there is none. */
HYDRA_MUST_USE bool settings_directory(struct settings *found, const char *tree, const char *repository);
/* The first config.yml or config.yaml. */
HYDRA_MUST_USE bool settings_config(struct settings *found, const char *tree, const char *repository);
bool settings_trusted(const struct settings *found);
/* Runs the commands under setup: in the worktree, one after another. False
 * when one failed, unless HYDRA_SETUP_CONTINUE is set. */
HYDRA_MUST_USE bool setup_run(const char *tree, const char *repository);
/* The commands under setup:. */
void setup_commands(struct words *commands, const char *config);
/* The lines of the file startup, which are typed into the terminal. */
void startup_commands(struct words *commands, const char *tree, const char *repository, bool quiet);

/* --- windows.c: the windows of a terminal --- */

/* The windows, panes and startup commands of a config.yml. */
struct pane { char *command, *split, *directory; struct words settings; };
struct window { char *name, *directory, *layout; struct words settings; struct pane *panes; size_t count; };
struct windows { struct window *all; size_t count; struct words startup; bool failed; };
void windows_parse(struct windows *windows, const char *text);
void windows_free(struct windows *windows);
/* Opens them and types the startup commands. Without an agent the first window
 * takes the place of the session's own; an agent keeps that for itself. */
void windows_open(const struct windows *windows, const struct start *start);
/* The panes of a built-in layout, "dev" or "full", unless the hook layout
 * makes its own. */
void windows_layout(const char *layout, const struct start *start);

/* --- template.c --- */

/* The file of a template in HYDRA_HOME/templates; says which there are when
 * there is none of that name. */
HYDRA_MUST_USE bool template_find(const char *name, char path[F_PATH]);
/* A top-level field such as layout, to free, or NULL. */
char *template_field(const char *path, const char *field);
/* The template with its variables filled in, and the worktree's own settings
 * after it; to free, or NULL. */
char *template_fill(const char *path, const struct start *start);

/* --- after.c: heads that wait for others --- */

/* after is a list of branch[:condition] with commas; says what is wrong. */
HYDRA_MUST_USE bool after_valid(const char *branch, const char *after);
/* Waits for all of them, an hour at most. */
HYDRA_MUST_USE bool after_wait(const char *after);

/* --- github.c --- */

/* The branch for an issue: issue-<number>-<title>. To free, or NULL after
 * saying why. */
char *github_issue_branch(const char *number);
char *github_issue_body(const char *number);
/* The branch of a pull request, with its commits on a local branch unless it is
 * only looked at. */
char *github_pull_branch(const char *number, bool look);
/* Pushes the branch and opens a pull request; its number, to free, or NULL. */
char *github_pull_create(const char *branch, bool draft);

/* --- spawn_many.c --- */

/* count heads called <branch>-1 and so on, or as many as agents says, such as
 * "claude:2,codex:1". An exit status. */
int spawn_many(const struct spawn_wish *wish, long count, const char *agents);

/* hydra spawn, and pr-create BRANCH [--draft] for hydra pr. */
int spawn_command(int argc, char **argv);
int pull_create_command(int argc, char **argv);
#endif
