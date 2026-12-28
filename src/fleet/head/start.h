#ifndef HYDRA_FLEET_HEAD_START_H
#define HYDRA_FLEET_HEAD_START_H
#include "fleet/admission/admission.h"
#include "fleet/fleet.h"
#include "fleet/state/heads.h"
#include "fleet/state/sessions.h"
#include "hydra_text.h"

/* What spawn and resume share: the agent, its terminal, and the record of the
 * instance that starts. What these functions say goes to standard error. */

/* --- profile.c: how an agent is started in a terminal --- */

/* A profile is one that Hydra knows, or one that the user registered in
 * HYDRA_HOME/profiles/<name>; the headless profiles of hydra exec are another
 * kind. */
enum profile_resume { RESUME_NONE, RESUME_SESSION, RESUME_LAST };
struct profile {
    char name[65], command[F_PATH];
    bool agent, own;             /* agent is false for "none", a plain shell */
    bool takes_task;
    enum profile_resume resume;
    char version[201];           /* of a known agent, once it was asked */
};
#define PROFILE_NONE ((struct profile){.name = "none"})
HYDRA_MUST_USE bool profile_find(struct profile *profile, const char *name);
/* Makes command the path of the program, which hydra agent list shows too; the
 * shell in a terminal could find another one. False when it is not installed. */
HYDRA_MUST_USE bool profile_locate(struct profile *profile);
/* The profile called wanted, or without one the default of the project or of
 * the user, or the only agent there is; says why there is none. */
HYDRA_MUST_USE bool profile_choose(struct profile *profile, const char *wanted);
/* The default, or the only agent there is; says nothing when there is none. */
HYDRA_MUST_USE bool profile_usual(struct profile *profile);
/* Whether Hydra knows an agent of this name. */
bool profile_known(const char *name);
/* Shows every profile to visit: those Hydra knows, then the user's own. */
void profile_each(void (*visit)(const struct profile *profile, void *context), void *context);
/* Asks a known agent for its version. */
void profile_ask_version(struct profile *profile);
/* What a program answers to --version within five seconds, or "". */
void profile_version(const char *program, char version[201]);
/* Whether the version is at least the one in minimum. */
bool profile_at_least(const struct profile *profile, const int minimum[3]);
/* An ID for a conversation, in the form of a UUID. */
HYDRA_MUST_USE bool profile_conversation(char id[64]);
/* The command line that starts it, to free, or NULL; says why. task is a file
 * whose text is the prompt, conversation an ID and settings a file, or NULL. */
char *profile_launch(const struct profile *profile, const char *task, const char *conversation, const char *settings);
/* The one that goes on with the last conversation; NULL when it cannot. */
char *profile_resume(const struct profile *profile, const char *conversation, const char *settings);

/* --- a start --- */

/* A head that is about to run: a new one, or a new instance of an old one. */
struct start {
    const char *branch;
    struct f_head head;
    char instance[64], record[F_PATH];   /* the instance and its directory */
    char tree[F_PATH], repository[F_PATH];
    char session[256];                   /* "-" without a terminal */
    bool headless;
    struct profile profile;
    char conversation[128];
    struct admission_owner place;        /* in the computer's limit on heads that run at once */
};
/* Sets the directories of head.id and instance, once the project is known. */
HYDRA_MUST_USE bool start_place_records(struct start *start);

/* --- listen.c: what an agent reports of itself --- */

/* Agents say in different ways that they wait for the user; lib/agent_hooks.sh
 * and lib/agent_status.sh say how each does and read it. This prepares it.
 * HYDRA_NO_AGENT_HOOKS=1 starts them without. */
enum listen { LISTEN_NOT, LISTEN_HOOKS, LISTEN_OUTPUT, LISTEN_PLUGIN };
/* For Claude Code it needs the profile's version. */
enum listen listen_how(const struct start *start);
/* The settings file for profile_launch, or NULL when it takes none. */
const char *listen_settings(const struct start *start, char path[F_PATH]);
/* The command with what the agent needs to report; frees command. */
char *listen_command(const struct start *start, char *command);
/* Writes the files that the command names into the instance's record. */
HYDRA_MUST_USE bool listen_prepare(const struct start *start);
/* The line that has Hydra read the terminal, for the launcher; to free. "" when
 * the agent does not report there. */
char *listen_line(const struct start *start);
/* The same now, for an agent that is typed into a shell. */
void listen_attach(const struct start *start);

/* --- terminal.c: tmux --- */

/* Whether tmux can be used; says why not. */
HYDRA_MUST_USE bool terminal_ready(void);
/* Finds a free session name for the branch and keeps it reserved until
 * f_unlock(session). A head that is resumed keeps the one it has. */
HYDRA_MUST_USE bool terminal_reserve(struct start *start);
/* Opens the session. Its first window prints a banner, runs command unless it
 * is NULL, and then is a shell. Nothing is typed. */
HYDRA_MUST_USE bool terminal_open(const struct start *start, const char *command);
void terminal_close(const struct start *start);
/* Runs a tmux command and says nothing; whether it succeeded. */
bool terminal_do(const char *const args[]);
/* The first line it prints, to free, or NULL. */
char *terminal_ask(const char *const args[]);
/* All it prints. */
char *terminal_text(const char *const args[]);
/* Gives 30% of a pane to a new one beside ("-h") or below ("-v") it; the ID of
 * the new one, to free, or NULL. */
char *terminal_split(const char *pane, const char *direction, const char *directory);
/* Types a line into a pane and presses Enter. */
bool terminal_type(const char *target, const char *line);
/* "=<session>:<window>.<pane>", which is exactly this one. */
HYDRA_MUST_USE bool terminal_target(const char *session, const char *place, char target[F_TMUX_TARGET]);
/* Shows the session in the user's terminal until the user leaves it. */
HYDRA_MUST_USE bool terminal_show(const char *session);

/* --- record.c: the record of a head and its instances --- */

/* What only a new head has. "" stands for nothing. */
struct head_new { const char *group, *after, *pull_request, *task, *scopes, *policy, *base; };
/* Makes the record of a new head. */
HYDRA_MUST_USE bool record_head(const struct start *start, const struct head_new *new);
/* Makes the record of start->instance beside the ones before it, and the
 * current one. record_undo takes it back. */
struct record_before { char instance[64], *session, *state, *superseded, *ended; };
HYDRA_MUST_USE bool record_instance(const struct start *start, const char *recipe, struct record_before *before);
HYDRA_MUST_USE bool record_undo(const struct start *start, const struct record_before *before);
void record_before_free(struct record_before *before);
HYDRA_MUST_USE bool record_event(const struct start *start, const char *type, const char *payload);

/* hydra resume [--terminal] BRANCH */
int resume_command(int argc, char **argv);
/* hydra regenerate */
int regenerate_command(int argc, char **argv);
#endif
