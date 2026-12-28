#define _XOPEN_SOURCE 700
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "internal.h"
#include "fleet_budget.h"
#include "snapshot.h"
#include "store.h"
#include "wake.h"
#include "worktree_look.h"
#include <sys/utsname.h>
/* A refresh of the local head snapshot (snapshot.h). In order: the project is
 * located once (one git command for the life of the process), the store is
 * read in this process, and then, side by side, tmux lists the live sessions,
 * git counts the uncommitted files that are on screen, and the shell
 * CLI describes leftover worktrees if the store shows any could exist. The
 * rows are written when the last of them has ended.
 *
 * git reads a whole worktree to count its uncommitted files, so it is asked
 * only for the count that is on screen: the one of the head Work shows. The
 * other worktrees keep the count they had; when one comes on screen it is
 * read at once. The worktree on screen is read again at the refresh that
 * finds anything done in it through Hydra or any output of its agent
 * (worktree_look.c), and otherwise after QUIET_READ_MS, so only a change made
 * silently from outside can take that long, and a refresh, to show. A
 * worktree that takes git too long keeps the count it had and is left alone
 * for a while, so one huge checkout never keeps the heads off the screen. */

#define SNAPSHOT_PROBES 4U
/* With a refresh every two seconds: every third. */
#define QUIET_READ_MS 5000L

/* DIFF_ASKING waits for what tmux says about the head's terminal. */
enum { DIFF_IDLE, DIFF_ASKING, DIFF_QUEUED, DIFF_RUNNING, DIFF_RESTING };

/* The uncommitted files of one worktree, and what it looked like when they
 * were counted. */
struct diff_entry {
    char worktree[STORE_PATH];
    struct worktree_look look, now;
    char session[STORE_TEXT];
    unsigned count;
    bool counted;
    /* The refresh before which git, having taken too long, is not asked
     * again. */
    unsigned long long rests_until;
    bool wanted;
    int state;
};

struct diff_probe {
    struct native_capture job;
    size_t entry;
};

struct native_snapshot {
    char hydra[STORE_PATH];
    struct store_location where;
    bool located;
    struct store_cache cache;
    struct diff_entry *diffs;
    size_t diff_count, diff_capacity;
    unsigned long long refresh;
    /* The refresh in flight. */
    bool active, read, failed, timed_out;
    struct timespec started;
    long budget_ms;
    char shown[TEXT];
    bool every, fresh;
    struct store_snapshot store;
    struct native_capture locate, sessions, leftovers;
    char *session_text, *leftover_rows;
    /* What tmux said about window activity at the latest refresh that asked
     * it, until snapshot_take_activity hands it over. */
    char *activity_text;
    struct diff_probe probes[SNAPSHOT_PROBES];
};

/* ---- where the records are ----------------------------------------------- */

static void physical_path(const char *path, char *out, size_t size) {
    char *resolved = path[0] ? realpath(path, NULL) : NULL;
    copy_text(out, size, resolved ? resolved : "");
    free(resolved);
}

/* HYDRA_HOME as the CLI resolves it, and this machine's name as lock owners
 * record it. */
static void locate_home(struct store_location *where) {
    const char *home = getenv("HYDRA_HOME"), *root = getenv("HYDRA_STATE_V2_ROOT"), *user = getenv("HOME");
    struct utsname machine;
    char fallback[STORE_PATH];
    if (!home || !home[0]) {
        store_path(fallback, sizeof(fallback), "%s/.hydra", user ? user : "");
        home = fallback;
    }
    physical_path(home, where->home, sizeof(where->home));
    if (!where->home[0]) copy_text(where->home, sizeof(where->home), home);
    if (root && root[0]) copy_text(where->state_root, sizeof(where->state_root), root);
    else store_path(where->state_root, sizeof(where->state_root), "%s/state/v2", where->home);
    if (gethostname(where->host, sizeof(where->host)) == 0 && where->host[0]) { where->host[sizeof(where->host) - 1U] = '\0'; return; }
    copy_text(where->host, sizeof(where->host), uname(&machine) == 0 ? machine.nodename : "unknown");
}

static long remaining_ms(const struct native_snapshot *s) {
    long elapsed = elapsed_ms(&s->started);
    return elapsed < s->budget_ms ? s->budget_ms - elapsed : 1L;
}

/* A finished command's output as text; NULL when it produced no complete
 * output. */
static char *command_output(struct native_capture *job) {
    bool success;
    FILE *output = native_capture_result(job, &success);
    char *text = NULL;
    long size;
    if (!output) return NULL;
    if (fseek(output, 0, SEEK_END) == 0 && (size = ftell(output)) >= 0 && fseek(output, 0, SEEK_SET) == 0 &&
        (text = malloc((size_t)size + 1U)) != NULL)
        text[fread(text, 1, (size_t)size, output)] = '\0';
    fclose(output);
    return text;
}

/* The same for a command the refresh cannot do without: records whether it
 * ran out of time. */
static char *command_text(struct native_snapshot *s, struct native_capture *job) {
    if (job->timed_out) s->timed_out = true;
    return command_output(job);
}

/* git names the common directory and the top level, one per line; outside a
 * repository it names neither, and the question is asked again next time. */
static void locate_accept(struct native_snapshot *s, char *text) {
    char *toplevel = text ? strchr(text, '\n') : NULL;
    if (toplevel) {
        *toplevel++ = '\0';
        toplevel[strcspn(toplevel, "\n")] = '\0';
        copy_text(s->where.toplevel, sizeof(s->where.toplevel), toplevel);
    }
    if (text) physical_path(text, s->where.common, sizeof(s->where.common));
    s->located = s->where.common[0] != '\0';
    free(text);
}

static void locate_start(struct native_snapshot *s) {
    char *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"--git-common-dir", (char *)"--show-toplevel", NULL};
    s->where.common[0] = '\0'; s->where.toplevel[0] = '\0';
    (void)native_capture_start(&s->locate, argv, remaining_ms(s));
}

/* ---- uncommitted files ---------------------------------------------------- */

static struct diff_entry *diff_find(struct native_snapshot *s, const char *worktree) {
    size_t i;
    for (i = 0; i < s->diff_count; i++) if (!strcmp(s->diffs[i].worktree, worktree)) return &s->diffs[i];
    return NULL;
}

static struct diff_entry *diff_add(struct native_snapshot *s, const char *worktree) {
    struct diff_entry *entry = diff_find(s, worktree);
    if (entry) return entry;
    if (s->diff_count == s->diff_capacity) {
        size_t next = s->diff_capacity ? s->diff_capacity * 2U : 16U;
        struct diff_entry *grown = realloc(s->diffs, next * sizeof(*grown));
        if (!grown) return NULL;
        s->diffs = grown; s->diff_capacity = next;
    }
    entry = &s->diffs[s->diff_count++];
    memset(entry, 0, sizeof(*entry));
    copy_text(entry->worktree, sizeof(entry->worktree), worktree);
    return entry;
}

/* Forgets worktrees no head of this refresh uses. Nothing is being read yet. */
static void diffs_compact(struct native_snapshot *s) {
    size_t from, to = 0;
    for (from = 0; from < s->diff_count; from++) if (s->diffs[from].wanted) s->diffs[to++] = s->diffs[from];
    s->diff_count = to;
}

/* Whether the count on screen is read at this refresh; DIFF_ASKING while only
 * the head's terminal can still say so. A headless agent has no terminal
 * that would show it at work. */
static int diff_due(const struct native_snapshot *s, const struct store_head *h, struct diff_entry *entry) {
    if (s->refresh < entry->rests_until) return DIFF_RESTING;
    worktree_look(h, &entry->look, &entry->now);
    copy_text(entry->session, sizeof(entry->session), h->live_key);
    if (s->fresh || !entry->counted || !strcmp(h->mode, "headless") || elapsed_ms(&entry->look.taken) >= QUIET_READ_MS ||
        !worktree_look_same(&entry->look, &entry->now)) return DIFF_QUEUED;
    return DIFF_ASKING;
}

static void diffs_plan(struct native_snapshot *s) {
    size_t i;
    for (i = 0; i < s->diff_count; i++) { s->diffs[i].wanted = false; s->diffs[i].state = DIFF_IDLE; }
    for (i = 0; i < s->store.head_count; i++) {
        const struct store_head *h = &s->store.heads[i];
        struct diff_entry *entry = h->worktree[0] ? diff_add(s, h->worktree) : NULL;
        if (!entry) continue;
        entry->wanted = true;
        if (s->every || !strcmp(h->branch, s->shown)) entry->state = diff_due(s, h, entry);
    }
    diffs_compact(s);
}

/* tmux has answered (or could not): a worktree that looks untouched is left
 * out when its head's terminal was silent too. */
static void diffs_resolve(struct native_snapshot *s) {
    size_t i;
    for (i = 0; i < s->diff_count; i++) {
        struct diff_entry *e = &s->diffs[i];
        if (e->state == DIFF_ASKING)
            e->state = worktree_terminal_silent(s->activity_text, e->session, e->look.wall) ? DIFF_IDLE : DIFF_QUEUED;
    }
}

static void probe_start(struct native_snapshot *s, struct diff_probe *probe, size_t entry) {
    struct diff_entry *e = &s->diffs[entry];
    /* Reading a worktree must not take the locks its agent's own git needs. */
    char *argv[] = {(char *)"git", (char *)"--no-optional-locks", (char *)"-C", e->worktree, (char *)"status", (char *)"--short", NULL};
    long budget = remaining_ms(s);
    probe->entry = entry;
    e->state = DIFF_RUNNING;
    if (native_capture_start(&probe->job, argv, budget < HYDRA_TUI_DIFF_BUDGET_MS ? budget : HYDRA_TUI_DIFF_BUDGET_MS)) return;
    /* A command that cannot start says nothing, which counts as no files. */
    e->count = 0; e->counted = true; e->look = e->now; e->state = DIFF_IDLE;
}

static void probe_accept(struct native_snapshot *s, struct diff_probe *probe) {
    struct diff_entry *e = &s->diffs[probe->entry];
    bool timed_out = probe->job.timed_out;
    char *text = command_output(&probe->job), *line;
    if (timed_out) {
        free(text);
        e->rests_until = s->refresh + HYDRA_TUI_DIFF_REST;
        e->state = DIFF_IDLE;
        return;
    }
    e->count = 0; e->counted = true;
    for (line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : line + strlen(line)) e->count++;
    free(text);
    e->look = e->now; e->state = DIFF_IDLE;
}

/* Finished reads are taken and waiting ones started, a few at a time. True
 * while any is running or waiting. */
static bool probes_step(struct native_snapshot *s) {
    size_t slot, next = 0;
    bool busy = false;
    for (slot = 0; slot < SNAPSHOT_PROBES; slot++) {
        struct diff_probe *probe = &s->probes[slot];
        if (probe->job.pid && native_capture_step(&probe->job)) probe_accept(s, probe);
        while (!probe->job.pid && next < s->diff_count) {
            if (s->diffs[next].state == DIFF_QUEUED) probe_start(s, probe, next);
            next++;
        }
        if (probe->job.pid) busy = true;
    }
    return busy;
}

static bool diff_lookup(void *context, const char *worktree, unsigned *count) {
    const struct diff_entry *entry = diff_find(context, worktree);
    if (!entry || !entry->counted) return false;
    *count = entry->count;
    return true;
}

/* ---- one refresh ---------------------------------------------------------- */

static bool store_has_head(const struct store_snapshot *store, const char *id, size_t length) {
    size_t i;
    for (i = 0; i < store->head_count; i++)
        if (strlen(store->heads[i].head_id) == length && !memcmp(store->heads[i].head_id, id, length)) return true;
    return false;
}

/* A session Hydra started ends its line with a colon and its head's ID. One of
 * another project is dropped: after tmux ended it can have taken a name that a
 * head here still has on record. */
static void sessions_of_store(const struct store_snapshot *store, char *text) {
    char *from = text, *to = text;
    while (from && *from) {
        size_t line = strcspn(from, "\n"), at = line, whole = line + (from[line] == '\n');
        while (at && from[at - 1U] != ':') at--;
        if (strncmp(from + at, "head_", 5U) || store_has_head(store, from + at, line - at)) { memmove(to, from, whole); to += whole; }
        from += whole;
    }
    if (to) *to = '\0';
}

/* tmux lists a live session as its name, a colon (no session name holds
 * one) and when each of its windows last produced output. The rows are written
 * from the names; the whole answer is kept for snapshot_take_activity, so the
 * one tmux command of a refresh also serves whoever watches activity. */
static void sessions_accept(struct native_snapshot *s, char *text) {
    char *from, *to;
    sessions_of_store(&s->store, text);
    free(s->activity_text);
    s->activity_text = text ? strdup(text) : NULL;
    s->session_text = text;
    for (from = to = text; from && *from; ) {
        size_t line = strcspn(from, "\n"), name = strcspn(from, ":\n");
        memmove(to, from, name);
        to += name; from += line;
        if (*from == '\n') { *to++ = '\n'; from++; }
    }
    if (to) *to = '\0';
}

/* Reads the store, then asks tmux, git and the CLI for what it cannot say. */
static void refresh_read(struct native_snapshot *s) {
    char *sessions[] = {(char *)"tmux", (char *)"list-sessions", (char *)"-F", (char *)"#{session_name}:#{W:#{window_activity} }:#{@hydra_head}", NULL};
    char *leftovers[] = {s->hydra, (char *)"tui", (char *)"--orphan-rows", NULL};
    s->read = true;
    if (!store_read(&s->where, &s->cache, &s->store)) { s->failed = true; return; }
    if (s->store.interactive) (void)native_capture_start(&s->sessions, sessions, remaining_ms(s));
    if (s->store.leftovers) (void)native_capture_start(&s->leftovers, leftovers, remaining_ms(s));
    diffs_plan(s);
}

/* True while the refresh still waits for a command. */
static bool refresh_advance(struct native_snapshot *s) {
    bool busy;
    if (s->locate.pid) {
        if (!native_capture_step(&s->locate)) return true;
        locate_accept(s, command_text(s, &s->locate));
    }
    if (!s->read) refresh_read(s);
    if (s->failed) return false;
    if (s->sessions.pid && native_capture_step(&s->sessions)) sessions_accept(s, command_text(s, &s->sessions));
    if (s->leftovers.pid && native_capture_step(&s->leftovers)) s->leftover_rows = command_text(s, &s->leftovers);
    if (!s->sessions.pid) diffs_resolve(s);
    busy = probes_step(s);
    return busy || s->sessions.pid || s->leftovers.pid;
}

static FILE *refresh_rows(struct native_snapshot *s) {
    FILE *rows = s->failed || s->timed_out ? NULL : tmpfile();
    if (!rows) return NULL;
    if (store_write(&s->store, s->session_text, diff_lookup, s, s->leftover_rows, rows) && fseek(rows, 0, SEEK_SET) == 0) return rows;
    fclose(rows);
    return NULL;
}

static void refresh_end(struct native_snapshot *s) {
    store_snapshot_free(&s->store);
    free(s->session_text); s->session_text = NULL;
    free(s->leftover_rows); s->leftover_rows = NULL;
    s->active = false;
}

void snapshot_begin(struct native_snapshot *s, const char *shown, bool fresh, long budget_ms) {
    if (s->active) return;
    s->active = true; s->read = s->failed = s->timed_out = false;
    s->refresh++;
    s->budget_ms = budget_ms;
    (void)clock_gettime(CLOCK_MONOTONIC, &s->started);
    s->every = shown == NULL; s->fresh = fresh;
    copy_text(s->shown, sizeof(s->shown), shown ? shown : "");
    if (!s->located) locate_start(s);
}

bool snapshot_active(const struct native_snapshot *s) {
    return s && s->active;
}

bool snapshot_step(struct native_snapshot *s, FILE **rows, bool *timed_out) {
    *rows = NULL; *timed_out = false;
    if (!s->active || refresh_advance(s)) return false;
    *rows = refresh_rows(s);
    *timed_out = s->timed_out;
    refresh_end(s);
    return true;
}

/* Every read of the refresh is stopped before any is waited for: cancelling
 * (a quit included) takes one grace period at worst, not one per read. */
void snapshot_cancel(struct native_snapshot *s) {
    struct native_capture *jobs[3 + SNAPSHOT_PROBES];
    size_t slot;
    if (!s || !s->active) return;
    jobs[0] = &s->locate; jobs[1] = &s->sessions; jobs[2] = &s->leftovers;
    for (slot = 0; slot < SNAPSHOT_PROBES; slot++) jobs[3 + slot] = &s->probes[slot].job;
    native_captures_destroy(jobs, 3 + SNAPSHOT_PROBES);
    refresh_end(s);
}

char *snapshot_take_activity(struct native_snapshot *s) {
    char *text = s ? s->activity_text : NULL;
    if (s) s->activity_text = NULL;
    return text;
}

const struct store_location *snapshot_where(const struct native_snapshot *s) {
    return s && s->located ? &s->where : NULL;
}

struct native_snapshot *snapshot_new(const char *hydra) {
    struct native_snapshot *s = calloc(1, sizeof(*s));
    size_t slot;
    if (!s) return NULL;
    copy_text(s->hydra, sizeof(s->hydra), hydra);
    s->locate.fd = s->sessions.fd = s->leftovers.fd = -1;
    for (slot = 0; slot < SNAPSHOT_PROBES; slot++) s->probes[slot].job.fd = -1;
    locate_home(&s->where);
    return s;
}

void snapshot_free(struct native_snapshot *s) {
    if (!s) return;
    snapshot_cancel(s);
    store_cache_free(&s->cache);
    free(s->diffs);
    free(s->activity_text);
    free(s);
}

int snapshot_print(const char *hydra, FILE *out) {
    struct native_snapshot *s = snapshot_new(hydra);
    const struct timespec pause = {0, 1000000L};
    FILE *rows = NULL;
    bool timed_out = false;
    char bytes[8192];
    size_t length;
    if (!s) return 1;
    snapshot_begin(s, NULL, true, HYDRA_TUI_LOCAL_CAPTURE_BUDGET_MS);
    while (!snapshot_step(s, &rows, &timed_out)) { wake_reset(); (void)nanosleep(&pause, NULL); }
    snapshot_free(s);
    if (!rows) { fputs(timed_out ? "hydra-tui: reading the head snapshot timed out\n" : "hydra-tui: the head snapshot could not be read\n", stderr); return 1; }
    while ((length = fread(bytes, 1, sizeof(bytes), rows)) > 0) (void)fwrite(bytes, 1, length, out);
    fclose(rows);
    return fflush(out) == 0 && !ferror(out) ? 0 : 1;
}
