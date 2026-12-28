#define _XOPEN_SOURCE 700
#include "fleet/head/spawn.h"
#include "fleet/events/events.h"
#include "fleet/head/head.h"
#include "fleet/reports/reports.h"
#include "fleet/state/locks.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* A head on its way. base is where a new branch starts, bound when a plan names
 * the commit; made is the first commit of a branch that was made here. */
struct coming { struct start *start; const struct spawn_wish *wish; char base[72], made[72], *command; bool bound; };

/* --- what it will be --- */

static bool wrong_branch_state(const char *before, const char *branch, const char *after) { fprintf(stderr, "Error: %s'%s'%s\n", before, branch, after); return false; }

/* The commit that a plan approved comes from a plan run's spawn step (command.c
 * in src/fleet/steps). What this head starts must not inherit it. */
static bool find_base(struct coming *c) {
    const char *set = getenv("HYDRA_WORKFLOW_SPAWN_BASE"); char name[256], *commit; const char *const args[] = {"rev-parse", "--verify", name, NULL}; bool found;
    c->bound = set && *set;
    if (f_format(name, sizeof(name), "%s^{commit}", c->bound ? set : "HEAD")) return false;
    commit = git_answer(NULL, args);
    found = commit && !f_copy(c->base, sizeof(c->base), commit);
    free(commit);
    if (!found) fprintf(stderr, c->bound ? "Error: the approved commit %s is not in this repository\n" : "Error: this repository has no commit to start from\n", c->bound ? set : "");
    (void)unsetenv("HYDRA_WORKFLOW_SPAWN_BASE");
    return found;
}
static bool name_it(struct start *start, const struct spawn_wish *wish) {
    start->branch = wish->branch; start->headless = wish->headless; start->profile = wish->profile;
    if (!f_id_new("head_", wish->branch, start->head.id) || !f_id_new("instance_", start->head.id, start->instance) || !start_place_records(start)) return false;
    return f_project_tree(start->head.project, start->head.id, start->tree) &&
        (start->profile.resume != RESUME_SESSION || profile_conversation(start->conversation));
}
/* The agent's command line; "" without an agent. */
static char *command_line(const struct start *start, const char *task) {
    char file[F_PATH], settings[F_PATH];
    if (!start->profile.agent) return calloc(1, 1);
    return f_path(file, sizeof(file), start->head.directory, "task") ? NULL : listen_command(start, profile_launch(&start->profile, *task ? file : NULL, start->conversation, listen_settings(start, settings)));
}

/* --- the worktree --- */

/* Held while another head of the project gets its worktree and runs its setup,
 * which can take minutes. */
static bool lock_worktrees(const struct coming *c, char name[160]) {
    const char *set = getenv("HYDRA_WORKTREE_LOCK_TRIES"); long tries = set && *set ? strtol(set, NULL, 10) : 12000;
    if (f_format(name, 160, "worktree_project_%s", c->start->head.project)) return false;
    if (f_lock_within(name, "spawn worktree creation", 5)) return true;
    fputs("Waiting for another head of this project to be set up...\n", stderr);
    if (f_lock_tries(name, "spawn worktree creation", tries)) return true;
    fprintf(stderr, "Error: another process is still changing this project's worktrees; '%s' was not started\nNext: try again when it is done\n", c->start->branch);
    return false;
}
static void take_back_tree(const struct coming *c) {
    char ref[F_PATH]; const char *const drop[] = {"update-ref", "-d", ref, c->made, NULL};
    if (!tree_remove(c->start->tree) || !*c->made || f_format(ref, sizeof(ref), "refs/heads/%s", c->start->branch)) return;
    /* Without this a second try would start from the commit of the first one,
     * and a fix made meanwhile, say to the setup command, would not be used. A
     * branch that was there before, or has moved on, stays. */
    (void)git_run(NULL, -1, drop);
}
/* A branch that existed can be behind the checkout: its own changes are those
 * since it left this line, not what others added here since. */
static void find_own_changes(struct coming *c, bool new) {
    static const char *const head[] = {"rev-parse", "HEAD", NULL}; char *tip = git_answer(c->start->tree, head), *common = NULL;
    if (tip) { const char *const args[] = {"merge-base", c->base, tip, NULL}; common = git_answer(NULL, args); }
    if (new && tip && f_copy(c->made, sizeof(c->made), tip)) *c->made = '\0';
    if (common && strlen(common) < sizeof(c->base)) (void)!f_copy(c->base, sizeof(c->base), common);
    free(tip); free(common);
}
static bool make_tree(struct coming *c) {
    struct f_head other; const char *branch = c->start->branch; bool new;
    if (f_head_of_branch(branch, &other)) return wrong_branch_state("head ", branch, " was created while waiting for admission; use hydra resume");
    fprintf(stderr, "Creating worktree for branch '%s'...\n", branch);
    if (c->bound && branch_there(branch, false)) return wrong_branch_state("branch ", branch, " appeared after the plan was approved; the plan creates it from its approved commit");
    new = !branch_there(branch, true);
    if (!tree_make(branch, c->start->tree, c->base)) return false;
    find_own_changes(c, new);
    if (setup_run(c->start->tree, c->start->repository)) return true;
    take_back_tree(c);
    return false;
}

/* --- the terminal --- */

static void run_hook(const struct coming *c, const char *name, const char *session) {
    const struct start *start = c->start;
    (void)hook_run(name, &(struct hook_about){start->tree, start->repository, session, start->branch, start->head.project, start->head.id, start->instance});
}
static char *read_windows(const struct coming *c) {
    struct settings found; const char *off = getenv("HYDRA_DISABLE_YAML"); char path[F_PATH];
    if (off && *off) return NULL;
    if (*c->wish->template) return template_find(c->wish->template, path) ? template_fill(path, c->start) : NULL;
    if (!settings_config(&found, c->start->tree, c->start->repository)) return NULL;
    if (settings_trusted(&found)) return f_read(found.path, 1024U * 1024U);
    fputs("Error: repository YAML config is not trusted or changed\nNext: review .hydra/config.yml and run 'hydra init --trust'\n", stderr);
    return NULL;
}
/* What is typed into the terminal, and whether the agent has to be typed after
 * it. Otherwise the launcher starts the agent, and nothing is typed. */
struct typing { struct windows windows; bool configured, template, any; };
static bool read_typing(const struct coming *c, struct typing *typing) {
    struct settings found; const char *off = getenv("HYDRA_DISABLE_YAML"); char *text = NULL; bool on = !(off && *off);
    *typing = (struct typing){.template = on && *c->wish->template};
    typing->configured = typing->template || (on && settings_config(&found, c->start->tree, c->start->repository));
    if (typing->configured) {
        if (!(text = read_windows(c))) return false;
        windows_parse(&typing->windows, text);
        free(text);
    } else startup_commands(&typing->windows.startup, c->start->tree, c->start->repository, false);
    typing->any = typing->template || typing->windows.count || typing->windows.startup.count;
    return !typing->windows.failed && !typing->windows.startup.failed;
}
static void arrange(const struct coming *c, const struct typing *typing) {
    /* Windows that the configuration describes replace the layout. */
    if (!typing->configured || (typing->template && !typing->windows.count)) windows_layout(c->wish->layout, c->start);
    windows_open(&typing->windows, c->start);
}
static bool type_agent(const struct coming *c) {
    char pane[F_TMUX_TARGET];
    listen_attach(c->start);
    return terminal_target(c->start->session, "0.0", pane) && terminal_type(pane, c->command);
}
static bool say_started(const struct start *start) {
    struct hydra_text payload = {0}; char *text; bool said;
    hydra_text_add(&payload, "{\"profile\":"); f_add_json(&payload, start->profile.name); hydra_text_add(&payload, start->headless ? ",\"terminal_mode\":\"headless\"}" : "}");
    text = hydra_text_take(&payload);
    said = text && record_event(start, "lifecycle.started", text);
    free(text);
    if (!said) fputs("Error: Failed to record lifecycle event\n", stderr);
    return said;
}
static bool observe(const struct start *start, const char *status) {
    const struct report_status now = {start->branch, status, "hydra", "exact", "", ""};
    return report_observed(&now) == REPORT_DONE;
}
static bool open_and_arrange(const struct coming *c, const struct typing *typing, bool *ran) {
    const struct start *start = c->start; bool typed = start->profile.agent && typing->any;
    fprintf(stderr, "Creating tmux session '%s'...\n", start->session);
    if (!listen_prepare(start) || !(*ran = terminal_open(start, typed ? NULL : c->command)) || !say_started(start)) return false;
    arrange(c, typing);
    if (start->profile.agent) fprintf(stderr, "Starting %s in session '%s'...\n", start->profile.name, start->session);
    return (!typed || type_agent(c)) && observe(start, "running");
}
/* *ran is true once an agent may have started. */
static bool begin(const struct coming *c, bool *ran) {
    const struct start *start = c->start; struct typing typing; bool begun;
    if (!record_event(start, "provenance.recorded", "{}")) return false;
    if (start->headless) begun = say_started(start) && observe(start, "idle");
    else { begun = read_typing(c, &typing) && open_and_arrange(c, &typing, ran); windows_free(&typing.windows); }
    if (begun) run_hook(c, "post-spawn", start->headless ? "" : start->session);
    return begun;
}

/* --- all of it --- */

/* The record stays and says that the head did not start. */
static void retire(const struct coming *c) {
    const struct start *start = c->start; char lock[96]; bool stopped = !f_format(lock, sizeof(lock), "state_%s", start->head.project) && f_lock(lock, "update lifecycle head");
    if (stopped) { stopped = f_record_put(start->head.directory, "desired-state", "stopped"); f_unlock(lock); }
    if (!stopped) { fputs("Error: Failed to retire durable head; session and worktree preserved\n", stderr); return; }
    (void)observe(start, "failed"); (void)!record_event(start, "lifecycle.spawn-failed", "{}");
    if (!start->headless) terminal_close(start);
    take_back_tree(c);
}
static bool commit(struct coming *c) {
    const struct spawn_wish *wish = c->wish; const struct head_new new = {wish->group, wish->after, wish->pull_request, wish->task, wish->scopes, wish->policy, c->base};
    if (c->start->headless ? f_copy(c->start->session, sizeof(c->start->session), "-") : !terminal_reserve(c->start)) { take_back_tree(c); return false; }
    run_hook(c, "pre-spawn", "");
    if (record_head(c->start, &new)) return true;
    fputs("Error: Failed to commit durable head state\n", stderr);
    if (!c->start->headless) f_unlock(c->start->session);
    take_back_tree(c);
    return false;
}
static bool admitted(struct coming *c, bool *ran) {
    char lock[160]; bool made;
    if (!lock_worktrees(c, lock)) return false;
    made = make_tree(c) && commit(c);
    f_unlock(lock);
    if (!made) return false;
    made = begin(c, ran);
    if (!c->start->headless) f_unlock(c->start->session);
    if (made) return true;
    fprintf(stderr, "Error: could not start head '%s'; it was removed again\n", c->start->branch);
    retire(c);
    return false;
}
static bool prepare(struct coming *c) {
    struct start *start = c->start; struct f_head other;
    if (!f_project_checkout(start->repository) || !f_project_ready(start->repository, start->head.project)) return false;
    if (f_head_of_branch(c->wish->branch, &other)) {
        fprintf(stderr, "Error: durable head state already exists for '%s'\nNext: use 'hydra resume %s' to create a new instance\n", c->wish->branch, c->wish->branch);
        return false;
    }
    return find_base(c) && name_it(start, c->wish) && (c->command = command_line(start, c->wish->task));
}
bool spawn_head(const struct spawn_wish *wish, struct start *start) {
    struct coming c = {.start = start, .wish = wish}; bool begun, ran = false;
    *start = (struct start){0};
    if (!after_wait(wish->after) || (!wish->headless && !terminal_ready())) return false;
    begun = prepare(&c) && !admission_owner_take(&start->place, start->instance, start->head.project);
    if (begun) {
        begun = admitted(&c, &ran);
        /* Without an agent nothing of it needs the place. */
        if (begun ? !start->profile.agent : !ran) admission_owner_leave(&start->place); else if (!begun) admission_owner_lose(&start->place);
    }
    free(c.command);
    return begun;
}

/* --- only looking --- */

static void preview_list(const struct words *lines, const char *none) {
    for (size_t i = 0; i < lines->count; i++) printf("    - %s\n", lines->at[i]);
    if (!lines->count) puts(none);
}
static void preview_setup(const char *repository) {
    struct settings found; struct words commands = {0};
    if (!settings_config(&found, repository, "") || !*found.root) { puts("  setup commands: (none)"); return; }
    if (!settings_trusted(&found)) { puts("  setup commands: blocked (repository config is not trusted or changed)"); return; }
    setup_commands(&commands, found.path);
    puts("  setup commands (trusted):"); preview_list(&commands, "    (none)");
    words_free(&commands);
}
static void preview_scopes(const char *scopes) {
    if (!*scopes) { puts("  scopes: (none)"); return; }
    puts("  scopes:");
    for (const char *line = scopes; *line; line += strcspn(line, "\n"), line += *line == '\n') printf("    - %.*s\n", (int)strcspn(line, "\n"), line);
}
static const char *or_dash(const char *text) { return *text ? text : "-"; }
bool spawn_preview(const struct spawn_wish *wish) {
    struct start start = {0}; char *command;
    if (!f_project_checkout(start.repository)) return false;
    if (!f_project_id(start.head.project)) {
        fprintf(stderr, "Error: project is not initialized\nNext: hydra init --profile %s   or   hydra init --no-agent\n", wish->profile.name);
        return false;
    }
    if (!name_it(&start, wish) || !(command = command_line(&start, wish->task))) return false;
    printf("Hydra spawn plan (no changes will be made)\n  project_id: %s\n  head_id: %s\n  instance_id: %s\n  branch: %s\n  worktree: %s\n", start.head.project, start.head.id, start.instance, wish->branch, start.tree);
    printf(branch_there(wish->branch, false) ? "  git: git worktree add -- <worktree> %s\n" : "  git: git worktree add -b %s -- <worktree>\n", wish->branch);
    printf("  layout: %s\n  terminal_mode: %s\n  profile: %s\n  launch: %s\n", wish->layout, wish->headless ? "headless" : "interactive", wish->profile.name, start.profile.agent ? command : "(plain shell; no agent)");
    printf("  group: %s\n  dependencies: %s\n  pr: %s\n  template: %s\n  task_bytes: %zu (content redacted)\n  completion_policy: %s\n", or_dash(wish->group), or_dash(wish->after), or_dash(wish->pull_request), or_dash(wish->template), strlen(wish->task), wish->policy);
    preview_scopes(wish->scopes); preview_setup(start.repository);
    puts("  state: create head and instance, then emit lifecycle.started");
    free(command);
    return true;
}
