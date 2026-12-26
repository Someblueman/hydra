#ifndef HYDRA_TUI_SETUP_MODEL_H
#define HYDRA_TUI_SETUP_MODEL_H
#include <stdbool.h>
#include <stddef.h>
/* Remote setup (U10) as the control centre sees it: a parsed `hydra remote
 * setup ... --json` envelope and the screen it calls for. Pure data: nothing
 * here runs a command, and the CLI stays the authority for every decision. */
#define SETUP_STEP_MAX 40
#define SETUP_ARG_MAX 16
#define SETUP_ARG_TEXT 320
#define SETUP_ROW_MAX 40
#define SETUP_REQUIREMENT_MAX 32
#define SETUP_AGENT_MAX 24
#define SETUP_CHOICE_MAX 16
#define SETUP_LISTED_MAX 16

/* error_code/error_message: steps[].error, the recorded failure of an
 * installer or sign-in that ran on the terminal (empty when none). */
struct setup_step { char id[80], status[24], detail[240], error_code[48], error_message[240]; };
/* One displayed plan member; nested members are flattened as "a.b". */
struct setup_row { char key[64], value[512]; };
/* command: the requirement's suggestion (an example fix; Hydra never runs it). */
struct setup_requirement { char name[64], status[16], detail[240], command[240]; bool blocking; };
/* name is the executable (cursor-agent), profile what --profile takes (cursor). */
struct setup_agent { char name[64], profile[64], status[24], path[240], version[64]; };
/* data.choices of `remote agents`: agents with an installer recipe; install
 * is true when the CLI offers install_argv (the agent is missing). */
struct setup_choice { char agent[64]; bool install; };
/* One row of `remote setup list`: status is the first open step's status
 * ("done" when complete, "unreadable" with error set); remote_changed: a step
 * may have changed the remote, so the setup is no longer edited in place;
 * upgrade: upgrade.summary of a finished setup whose host runs another Hydra. */
struct setup_listed { char name[128], destination[256], ssh_config[1024], status[24], next_step[80], error[48], upgrade[160]; bool complete, remote_changed; };

struct setup_envelope {
    bool parsed, ok, complete;
    int exit_status;
    char command[48], name[128], destination[256];
    /* data.project: the checkout setup put on the host (or ""), the local
     * repository it came from, and whether it has a .hydra configuration. */
    char project_path[SETUP_ARG_TEXT], project_repository[SETUP_ARG_TEXT];
    bool project_config;
    char code[48], message[320], recovery[480];
    struct setup_step steps[SETUP_STEP_MAX];
    size_t step_count;
    /* data.next: the CLI's own next command (argv[0] is "hydra"). */
    char next_step[80];
    char argv[SETUP_ARG_MAX][SETUP_ARG_TEXT];
    size_t argc;
    /* approval_required / approval_mismatch: data.plan and data.plan_sha256. */
    char plan_kind[32], plan_sha256[72], fingerprint[160];
    struct setup_row plan[SETUP_ROW_MAX];
    size_t plan_count;
    bool plan_cut; /* a value or a row of the plan does not fit; it cannot be approved from here */
    struct setup_requirement requirements[SETUP_REQUIREMENT_MAX];
    size_t requirement_count;
    struct setup_agent agents[SETUP_AGENT_MAX];
    size_t agent_count;
    struct setup_choice choices[SETUP_CHOICE_MAX];
    size_t choice_count;
    struct setup_listed listed[SETUP_LISTED_MAX];
    size_t listed_count;
    /* host_key_changed: the presented key and the file holding the old one. */
    char presented[160], key_file[320], key_host[256];
};

enum setup_screen {
    SETUP_SCREEN_NONE, SETUP_SCREEN_FORM, SETUP_SCREEN_RUNNING, SETUP_SCREEN_STEPS,
    SETUP_SCREEN_TRUST_KEY, SETUP_SCREEN_PLAN, SETUP_SCREEN_KEY_CHANGED, SETUP_SCREEN_PREFLIGHT,
    SETUP_SCREEN_AGENTS, SETUP_SCREEN_UNKNOWN, SETUP_SCREEN_HANDOFF, SETUP_SCREEN_ERROR, SETUP_SCREEN_DONE,
    SETUP_SCREEN_DUPLICATE /* the form's name already has an unfinished setup */
};

/* Plain-language account of an error code (U7): what happened, and what Enter
 * does next. action is NULL when Enter has nothing safe to offer. */
struct setup_explanation { const char *title, *body, *action; };

/* What a ready host offers next, the likeliest first: without a project there
 * a task has nowhere to run, so putting one there leads. */
enum setup_done_choice { SETUP_DONE_PROJECT, SETUP_DONE_TASK, SETUP_DONE_WORK, SETUP_DONE_CHOICES };
enum setup_done_choice setup_done_choice(const struct setup_envelope *e, size_t row);
/* The agent a first head on the host can use: the first one signed in during
 * setup, else the first one installed; NULL for none. */
const char *setup_ready_agent(const struct setup_envelope *e);
/* Whether a head can start with this agent profile: pi runs headless only. */
bool setup_starts_heads(const char *profile);
/* The profile a head on the host can start with, or NULL when this agent is
 * not where Hydra finds it there. */
const char *setup_head_profile(const struct setup_agent *a);

/* Parses text (length bytes, caller-owned) into *e. Returns 0, or -1 when the
 * text is not a version 1 Hydra envelope; *e then has parsed == false. */
int setup_envelope_parse(struct setup_envelope *e, const char *text, size_t length, int exit_status);
enum setup_screen setup_screen_for(const struct setup_envelope *e);
void setup_explain(const char *code, struct setup_explanation *out);
/* Short user-facing names for step ids and statuses. */
void setup_step_label(const char *id, char *out, size_t size);
void setup_running_label(const char *id, char *out, size_t size);
const char *setup_status_label(const char *status);
const char *setup_status_mark(const char *status, bool ascii);
bool setup_status_finished(const char *status);
/* The requirement that decides whether heads can run on the host (tmux 3.0
 * or newer) when preflight reported it as not ok; NULL otherwise. Keyed on
 * the requirement name, never on its detail text. */
const struct setup_requirement *setup_heads_requirement(const struct setup_envelope *e);
/* Requirements stop setup until they are installed: preflight reported
 * prerequisite_missing, or a blocking requirement is not ok. */
bool setup_preflight_blocked(const struct setup_envelope *e);
/* An agent on the host can run now: on its PATH or at a recorded location. */
bool setup_agent_usable(const struct setup_envelope *e);
/* The agents screen's recommended row while no agent on the host is usable:
 * the first choice whose agent this machine also runs (local, count names),
 * else the first choice. Returns its row (the choice's index plus one), or 0
 * (Continue setup) once an agent is usable or when nothing is offered. */
size_t setup_recommended_row(const struct setup_envelope *e, const char *const local[], size_t count);
/* First step that is neither done nor skipped, or NULL. */
const struct setup_step *setup_open_step(const struct setup_envelope *e);
/* One-line summary for a host list row. */
void setup_listed_summary(const struct setup_listed *l, char *out, size_t size);
/* True when data.next.argv is a `hydra remote <setup command> NAME ...` for
 * this NAME using only known setup options, and any approval token in it is
 * exactly the plan the user was shown. `hydra remote setup remove NAME
 * --approve HASH` is accepted only for a shown removal plan. */
bool setup_argv_valid(const struct setup_envelope *e, const char *name);
/* Steps that must own the terminal: agent installers and provider sign-in. */
bool setup_step_needs_terminal(const char *step);
/* Form validation mirrors the CLI's syntax checks for immediate feedback; the
 * CLI still validates. Returns NULL or a message. */
const char *setup_name_problem(const char *name);
const char *setup_destination_problem(const char *destination);
const char *setup_config_problem(const char *path);
bool setup_config_expand(const char *path, const char *home, char *out, size_t size);
/* Suggested NAME for a destination: its host part with unusable characters
 * dropped (may be empty). */
void setup_default_name(const char *destination, char *out, size_t size);
#endif
