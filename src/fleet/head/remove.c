#define _XOPEN_SOURCE 700
#include "fleet/head/head.h"
#include "fleet/admission/admission.h"
#include "fleet/events/events.h"
#include "fleet/sessions/sessions.h"
#include "fleet/messages/messages.h"
#include "fleet/reports/reports.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/state/sessions.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* A head that is being removed. session is "" when it has no terminal, and tree
 * when the recorded worktree is gone already. */
struct going { const char *branch; struct f_head head; char instance[64], recorded[F_PATH], tree[F_PATH], repository[F_PATH], session[256], state[32]; };

static bool load(struct going *g, const char *branch) {
    char project[F_PATH], mode[32], *real; bool fits;
    *g = (struct going){.branch = branch};
    if (!f_head_of_branch(branch, &g->head) || f_format(project, sizeof(project), "%s/projects/%s", f_state_root(), g->head.project)) {
        fprintf(stderr, "Error: no Hydra head for branch '%s'\n", branch);
        return false;
    }
    f_record_copy(g->head.directory, "current-instance", g->instance, sizeof(g->instance));
    if (!f_valid_id(g->instance, "instance_")) *g->instance = '\0';
    f_record_copy(g->head.directory, "worktree", g->recorded, sizeof(g->recorded));
    real = *g->recorded ? realpath(g->recorded, NULL) : NULL; fits = !f_copy(g->tree, sizeof(g->tree), real); free(real);
    if (!fits) return false;
    f_record_copy(project, "repo-root", g->repository, sizeof(g->repository));
    f_record_copy(g->head.directory, "desired-state", g->state, sizeof(g->state));
    f_record_copy(g->head.directory, "session", g->session, sizeof(g->session));
    f_record_copy(g->head.directory, "terminal-mode", mode, sizeof(mode));
    if (!strcmp(mode, "headless") || !strcmp(g->session, "-")) *g->session = '\0';
    return true;
}

/* --- the record --- */

static bool lock_named(const struct going *g, const char *kind, const char *id, const char *operation, char name[160]) {
    return !f_format(name, 160, *id ? "%s_%s_%s" : "%s_%s", kind, g->head.project, id) && f_lock(name, operation);
}
static bool set_state(const struct going *g, const char *state) {
    char lock[160]; bool done;
    if (!lock_named(g, "state", "", "update lifecycle head", lock)) return false;
    done = f_record_is(g->head.directory, "branch", g->branch) && f_record_put(g->head.directory, "desired-state", state);
    f_unlock(lock);
    return done;
}
static bool add_event(const struct going *g, const char *type, const char *payload) {
    struct event_stream stream;
    return !*g->instance || (event_stream_of(&stream, g->head.project, g->head.id) && event_record(&stream, &(struct event_new){g->instance, type, "hydra", "local", payload, ""}, NULL));
}
static void tell_hook(const struct going *g, const char *name, const char *tree) {
    (void)hook_run(name, &(struct hook_about){tree, g->repository, *g->session ? g->session : "-", g->branch, g->head.project, g->head.id, g->instance});
}
static bool announce(const struct going *g, const char *transcript) {
    char payload[64];
    if (!*g->instance) return true;
    tell_hook(g, "pre-teardown", g->recorded);
    return transcript_keep(&g->head, g->instance, *g->session ? g->session : NULL, transcript) && set_state(g, "stopping") &&
        !f_format(payload, sizeof(payload), "{\"transcript_policy\":\"%s\"}", transcript) && add_event(g, "lifecycle.teardown-requested", payload);
}
/* The place in the computer's limit that the instance holds. */
static bool leave_admission(const struct going *g) {
    char record[F_PATH], id[ADMISSION_TOKEN];
    if (f_format(record, sizeof(record), "%s/instances/%s", g->head.directory, g->instance)) return false;
    if (!f_record_file(record, "admission-id")) return true;
    f_record_copy(record, "admission-id", id, sizeof(id));
    return admission_give_back(id, false);
}
static bool finish(const struct going *g) {
    const struct report_status ended = {g->branch, "exited", "hydra", "exact", "", ""};
    if (!set_state(g, "stopped")) return false;
    if (!*g->instance) return true;
    if (report_observed(&ended) != REPORT_DONE || !leave_admission(g) || !add_event(g, "lifecycle.torn-down", "{}")) return false;
    session_ended_maintain(g->head.project, g->head.id);
    tell_hook(g, "post-teardown", "");
    return true;
}
static bool drop_tree(const char *path) { return f_present(path) == F_MISSING || !f_remove_tree(path); }
static bool drop_claims(const struct going *g, const char *directory) {
    struct f_names claims; char claim[F_PATH]; bool done = f_names_load(&claims, directory, "claim_");
    for (size_t i = 0; i < claims.count; i++)
        if (!f_path(claim, sizeof(claim), directory, claims.names[i]) && f_record_is(claim, "owner-head", g->head.id) && !drop_tree(claim)) done = false;
    f_names_free(&claims);
    return done;
}
/* What the head reserved among others that work at the same time. */
static bool release_shared(const struct going *g) {
    char lock[160], path[F_PATH]; bool done;
    if (!lock_named(g, "resources", "", "parallel teardown resources", lock)) return false;
    done = !f_format(path, sizeof(path), "%s/projects/%s/resources/%s", f_state_root(), g->head.project, g->head.id) && drop_tree(path);
    f_unlock(lock);
    if (!done || !lock_named(g, "claims", "", "parallel teardown claims", lock)) return false;
    done = !f_format(path, sizeof(path), "%s/projects/%s/claims", f_state_root(), g->head.project) && drop_claims(g, path);
    f_unlock(lock);
    return done;
}

/* --- the terminal --- */

/* Whether this command runs in the terminal that is about to close. */
static bool inside(const char *session) {
    const char *pane = getenv("TMUX_PANE"); char *argv[] = {(char *)"tmux", (char *)"display-message", (char *)"-p", (char *)"-t", (char *)pane, (char *)"#{session_name}", NULL};
    char *here = pane && *pane ? f_answer_line(argv) : NULL; bool same = here && !strcmp(here, session);
    free(here);
    return same;
}
/* The rest is done without the terminal. */
static void let_go_of_terminal(void) {
    int null = open("/dev/null", O_RDWR);
    (void)fflush(stdout);
    signal(SIGHUP, SIG_IGN);
    if (null < 0) return;
    (void)dup2(null, STDIN_FILENO); (void)dup2(null, STDOUT_FILENO); (void)dup2(null, STDERR_FILENO);
    if (null > STDERR_FILENO) (void)close(null);
}
static bool close_session(const char *session) {
    char target[F_TMUX_TARGET], *argv[] = {(char *)"tmux", (char *)"kill-session", (char *)"-t", target, NULL}; struct f_capture cap = {0}; bool closed;
    printf("  Killing tmux session '%s'...\n", session);
    if (inside(session)) let_go_of_terminal();
    closed = f_session_target(session, target) && !f_run(argv, NULL, 0, 30, &cap) && !cap.status;
    f_capture_free(&cap);
    if (!closed) fprintf(stderr, "  Failed to kill tmux session '%s'\n", session);
    return closed;
}
/* Under the state lock, so that nothing else changes the head meanwhile. */
static bool end_terminal(const struct going *g) {
    char lock[160]; bool ended = true;
    if (!lock_named(g, "state", "", "head state mutation", lock)) { fputs("Error: Failed to acquire head state lock\n  Failed to acquire state lock; session left intact\n", stderr); return false; }
    /* The terminal of a stopped head was closed when it stopped; the name may
     * be another head's now. */
    if (!strcmp(g->state, "stopped")) puts("  The head was already stopped, completing durable teardown...");
    else if (!*g->session) puts("  Headless execution has no tmux session; completing durable teardown...");
    else if (f_session_there(g->session, g->head.project)) ended = close_session(g->session);
    else printf("  Session '%s' not found, completing durable teardown...\n", g->session);
    f_unlock(lock);
    return ended;
}

/* --- all of it --- */

static bool end_tree(const struct going *g, enum tree_untracked untracked) {
    if (!*g->tree) return true;
    /* The agent could still write until its terminal closed, and a question may
     * have been open meanwhile. */
    if (!tree_removable(g->tree, untracked == TREE_PROTECT ? TREE_PROTECT : TREE_ANSWERED)) {
        fprintf(stderr, "  The files changed while the head was being removed; worktree and state of '%s' kept\n", g->branch);
        return false;
    }
    printf("  Removing worktree at '%s'...\n", g->tree);
    if (tree_remove(g->tree)) return true;
    fprintf(stderr, "  Failed to remove worktree for '%s'\n", g->branch);
    return false;
}
static bool take_down(const struct going *g, const struct removal *how) {
    const char *problem;
    if (!announce(g, how->transcript) || !end_terminal(g) || !end_tree(g, how->untracked)) return false;
    if ((problem = message_archive(g->branch))) fprintf(stderr, "Error: %s\n", problem);
    if (!release_shared(g)) { fputs("  Parallel claims or resources remain recorded for recovery\n", stderr); return false; }
    return finish(g);
}
bool head_remove(const char *branch, const struct removal *how) {
    struct going going; char lock[160]; bool done;
    if (!load(&going, branch)) return false;
    if (*going.tree && !tree_removable(going.tree, how->untracked)) {
        fprintf(stderr, "Error: Refusing to kill '%s'; session and state left intact\n", branch);
        return false;
    }
    /* Held to the end, so that the head is not started again or removed twice
     * meanwhile. The project's state lock is not: removing a large worktree
     * takes seconds, and other heads report to that state. */
    if (!lock_named(&going, "resume", going.head.id, "remove head", lock)) {
        fprintf(stderr, "  Another command is starting or removing '%s'; it was left as it is\n", branch);
        return false;
    }
    done = load(&going, branch) && take_down(&going, how);
    f_unlock(lock);
    return done;
}

/* --- a head whose terminal went away by itself --- */

static bool terminal_gone(const struct going *g) { return *g->session && strcmp(g->state, "stopped") && !f_session_there(g->session, g->head.project); }
/* That it ended is recorded as when it is removed, so that its session ends
 * then and is summarised. */
static bool mark_ended(const struct going *g) {
    if (!set_state(g, "stopped")) return false;
    if (add_event(g, "lifecycle.torn-down", "{\"reconciled\":true}") && *g->instance) {
        (void)leave_admission(g);
        session_ended_maintain(g->head.project, g->head.id);
    }
    (void)message_archive(g->branch);
    return true;
}
bool head_lost(const char *branch) {
    struct going going;
    return load(&going, branch) && terminal_gone(&going);
}
bool head_end_lost(const char *branch) {
    struct going going; char lock[160]; bool done;
    if (!load(&going, branch) || !terminal_gone(&going)) return false;
    /* Whoever starts it again holds this lock until it has a terminal. */
    if (!lock_named(&going, "resume", going.head.id, "stop dead head", lock)) return false;
    done = load(&going, branch) && terminal_gone(&going) && mark_ended(&going);
    f_unlock(lock);
    return done;
}
