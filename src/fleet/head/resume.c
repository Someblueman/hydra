#include "fleet/head/start.h"
#include "fleet/events/events.h"
#include "fleet/sessions/sessions.h"
#include "fleet/head/head.h"
#include "fleet/reports/reports.h"
#include "fleet/state/locks.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* A head whose terminal is gone gets a new instance: the same branch, worktree
 * and conversation. */
struct resuming { struct start start; char previous[64], previous_session[256], settings[F_PATH]; bool terminal_only; };

static bool say(const char *before, const char *branch, const char *after) { fprintf(stderr, "Error: %s'%s'%s\n", before, branch, after); return false; }

/* --- what is on record --- */

static bool load_instance(const struct start *start, char instance[64], char session[256]) {
    char record[F_PATH];
    f_record_copy(start->head.directory, "current-instance", instance, 64);
    if (!f_valid_id(instance, "instance_") || f_format(record, sizeof(record), "%s/instances/%s", start->head.directory, instance) || !f_record_directory(start->head.directory, "instances"))
        return say("head ", start->branch, " has no valid current instance");
    f_record_copy(record, "session", session, 256);
    return true;
}
static bool still_live(const struct start *start, const char *session) { return !start->headless && *session && f_session_there(session, start->head.project); }
static bool load(struct resuming *r, const char *branch) {
    struct start *start = &r->start; char record[F_PATH];
    start->branch = branch;
    if (!f_head_of_branch(branch, &start->head)) { fprintf(stderr, "Error: no Hydra head for branch '%s'\n", branch); return false; }
    start->headless = f_record_is(start->head.directory, "terminal-mode", "headless");
    if (!load_instance(start, r->previous, r->previous_session)) return false;
    if (still_live(start, r->previous_session)) { fprintf(stderr, "Error: head '%s' is already live in %s\n", branch, r->previous_session); return false; }
    f_record_copy(start->head.directory, "worktree", start->tree, sizeof(start->tree));
    f_project_root(start->head.project, start->repository);
    if (!*start->repository && f_copy(start->repository, sizeof(start->repository), start->tree)) return false;
    if (f_format(record, sizeof(record), "%s/instances/%s", start->head.directory, r->previous)) return false;
    f_record_copy(record, "provider-session-id", start->conversation, sizeof(start->conversation));
    return true;
}
/* Restarting only the terminal never makes, resets or cleans a worktree, so
 * all work stays exactly as it is. */
static bool tree_there(const struct resuming *r) {
    const char *tree = r->start.tree;
    if (!r->terminal_only) return *tree || (fputs("Error: head has no stored worktree path\n", stderr), false);
    if (r->start.headless) return say("head ", r->start.branch, " is headless and has no terminal to restart");
    if (*tree && f_record_file(tree, ".git")) return true;
    if (*tree && f_record_directory(tree, ".git")) return true;
    fprintf(stderr, "Error: the worktree of '%s' is missing%s%s%s; Hydra will not recreate it when restarting a terminal. Inspect it with 'hydra lifecycle %s', or remove the head\n",
        r->start.branch, *tree ? " (" : "", tree, *tree ? ")" : "", r->start.branch);
    return false;
}

/* --- the agent --- */

static bool load_agent(struct start *start) {
    char name[65], *command; bool good;
    f_record_copy(start->head.directory, "profile", name, sizeof(name));
    if (!*name || !strcmp(name, "-") || !strcmp(name, "none")) { start->profile = PROFILE_NONE; return true; }
    if (!profile_find(&start->profile, name) || !profile_locate(&start->profile)) return say("profile ", name, " is unavailable; use --no-agent at initial spawn or install it");
    good = (command = profile_resume(&start->profile, start->conversation, NULL)) != NULL;
    free(command);
    if (!good) return say("profile ", name, " has no supported resume recipe");
    profile_ask_version(&start->profile);
    return true;
}
/* The recipe names the settings file, which is in the new instance. */
static char *recipe_of(const struct start *start) {
    char path[F_PATH];
    return start->profile.agent ? profile_resume(&start->profile, start->conversation, listen_settings(start, path)) : calloc(1, 1);
}

/* --- the new instance --- */

static bool abandon(const struct resuming *r, const struct record_before *before) {
    if (!r->start.headless) terminal_close(&r->start);
    if (!record_undo(&r->start, before)) fputs("Error: failed to restore the prior lifecycle instance\n", stderr);
    return false;
}
static bool open_terminal(const struct start *start, char *recipe) {
    char *command = recipe && start->profile.agent ? listen_command(start, recipe) : recipe; bool opened = command && terminal_open(start, command);
    free(command);
    return opened;
}
static bool announce(const struct resuming *r) {
    const struct start *start = &r->start; struct hydra_text payload = {0}; char *text; bool said;
    const struct report_status now = {start->branch, start->headless ? "idle" : "running", "hydra", "exact", "", ""};
    hydra_text_format(&payload, "{\"previous_instance_id\":\"%s\",\"profile\":", r->previous); f_add_json(&payload, start->profile.name);
    hydra_text_add(&payload, start->headless ? ",\"terminal_mode\":\"headless\"}" : "}");
    text = hydra_text_take(&payload);
    said = text && record_event(start, "lifecycle.resumed", text) && report_observed(&now) == REPORT_DONE;
    free(text);
    return said;
}
static bool begin(const struct resuming *r, const char *recipe) {
    return listen_prepare(&r->start) && (r->start.headless || open_terminal(&r->start, strdup(recipe)));
}
/* *ran is true once something of the new instance may have started. */
static bool start_instance(struct resuming *r, bool *ran) {
    struct start *start = &r->start; struct record_before before; char *recipe; bool started;
    if (!f_id_new("instance_", start->head.id, start->instance) || !start_place_records(start) || !(recipe = recipe_of(start))) return false;
    if ((started = record_instance(start, recipe, &before))) {
        started = begin(r, recipe);
        *ran = started && !start->headless;
        if (!started || !announce(r)) started = abandon(r, &before);
    }
    free(recipe); record_before_free(&before);
    return started;
}

/* --- all of it --- */

static bool tree_ready(const struct resuming *r) {
    if (!tree_there(r)) return false;
    return r->terminal_only || f_present(r->start.tree) != F_MISSING || tree_make(r->start.branch, r->start.tree, "HEAD");
}
static bool unchanged(const struct resuming *r) {
    struct f_head head; char instance[64], session[256];
    if (f_head_of_branch(r->start.branch, &head) && !strcmp(head.id, r->start.head.id) && load_instance(&r->start, instance, session) && !strcmp(instance, r->previous) && !still_live(&r->start, r->previous_session)) return true;
    fputs("Error: head changed while waiting for admission; inspect its current instance\n", stderr);
    return false;
}
static bool with_name(struct resuming *r, bool *ran) {
    struct start *start = &r->start; bool started;
    if (!tree_ready(r)) return false;
    if (start->headless) return !f_copy(start->session, sizeof(start->session), "-") && start_instance(r, ran);
    if (!terminal_ready() || !terminal_reserve(start)) return false;
    started = start_instance(r, ran);
    f_unlock(start->session);
    return started;
}
static void leave_previous(const struct resuming *r) {
    char record[F_PATH], id[ADMISSION_TOKEN];
    if (f_format(record, sizeof(record), "%s/instances/%s", r->start.head.directory, r->previous) || !f_record_file(record, "admission-id")) return;
    f_record_copy(record, "admission-id", id, sizeof(id));
    (void)!admission_give_back(id, true);
}
static int run(struct resuming *r, const char *claim) {
    struct start *start = &r->start; char lock[160]; bool ran = false, started; int refused;
    if ((refused = admission_owner_take(&start->place, claim, start->head.project))) return refused;
    started = !f_format(lock, sizeof(lock), "resume_%s_%s", start->head.project, start->head.id) && f_lock(lock, "resume admitted head");
    if (started) {
        started = unchanged(r) && with_name(r, &ran);
        if (started && start->headless) leave_previous(r);
        f_unlock(lock);
    }
    if (started ? !start->profile.agent : !ran) admission_owner_leave(&start->place); else if (!started) admission_owner_lose(&start->place);
    if (!started) return 1;
    session_ended_maintain(start->head.project, start->head.id);
    printf("Resumed %s %s%s (instance %s)\n", start->branch, start->headless ? "headlessly" : "in ", start->headless ? "" : start->session, start->instance);
    return 0;
}
int resume_command(int argc, char **argv) {
    struct resuming r = {.terminal_only = argc && !strcmp(argv[0], "--terminal")}; const char *branch = r.terminal_only ? argv[1] : argc ? argv[0] : NULL; char claim[64];
    (void)setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc != 1 + r.terminal_only || !*branch) { fputs("Usage: hydra resume [--terminal] <branch>\n", stderr); return 1; }
    if (!load(&r, branch) || !tree_there(&r) || !load_agent(&r.start) || !f_id_new("claim_", branch, claim)) return 1;
    /* Its terminal is gone, so its agent is too; the new one needs that place. */
    if (!r.start.headless) leave_previous(&r);
    return run(&r, claim);
}
