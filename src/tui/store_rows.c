#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "hydra_text.h"
#include "text.h"
#include "store_internal.h"
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ---- recovery findings the store alone decides --------------------------- */

/* A terminal-mode file that is absent, or has an exact mode line. */
static bool mode_valid(const struct mode_file *m) {
    return !m->regular || m->interactive || m->headless;
}

static void mode_recorded(const struct mode_file *m, char *out, size_t size) {
    copy_text(out, size, m->has_bytes ? m->first : "interactive");
}

/* A session of "-" belongs to headless records, and only to them. */
static bool session_fits(const char *mode, const char *session) {
    if (!strcmp(mode, "headless")) return !strcmp(session, "-");
    if (!strcmp(mode, "interactive")) return strcmp(session, "-") != 0;
    return true;
}

static bool head_fields_valid(struct head_files *f, const char *directory, const char *id, const char *branch, const char *mode) {
    char value[STORE_TEXT], session[STORE_TEXT];
    (void)store_head_line(f, directory, F_HEAD_ID, value, sizeof(value));
    if (!store_valid_id(id) || strcmp(value, id)) return false;
    (void)store_head_line(f, directory, F_SESSION, session, sizeof(session));
    if (!branch[0] || !session[0]) return false;
    return mode_valid(store_mode_at(&f->mode, directory)) && session_fits(mode, session);
}

static bool instance_fields_valid(struct head_files *f, const char *directory, const char *instance, const char *mode) {
    char instance_dir[STORE_PATH], value[STORE_TEXT], recorded[STORE_TEXT];
    const struct mode_file *file;
    store_path(instance_dir, sizeof(instance_dir), "%s/instances/%s", directory, instance);
    if (!store_valid_id(instance) || !store_is_directory(instance_dir)) return false;
    (void)store_instance_line(f, instance_dir, I_ID, value, sizeof(value));
    file = store_mode_at(&f->instance_mode, instance_dir);
    if (strcmp(value, instance) || !mode_valid(file)) return false;
    mode_recorded(file, recorded, sizeof(recorded));
    (void)store_instance_line(f, instance_dir, I_SESSION, value, sizeof(value));
    return !strcmp(recorded, mode) && session_fits(recorded, value);
}

/* Head directories whose records do not form a valid head. */
static void invalid_heads(const struct reader *r, struct hydra_text *out) {
    size_t i;
    for (i = 0; r->project_dir[0] && i < r->count; i++) {
        char directory[STORE_PATH], branch[STORE_TEXT], instance[STORE_TEXT], mode[STORE_TEXT];
        struct head_files *f = &r->files[i];
        store_path_child(directory, sizeof(directory), r->heads_dir, r->names[i]);
        (void)store_head_line(f, directory, F_BRANCH, branch, sizeof(branch));
        (void)store_head_line(f, directory, F_CURRENT, instance, sizeof(instance));
        mode_recorded(store_mode_at(&f->mode, directory), mode, sizeof(mode));
        if (head_fields_valid(f, directory, r->names[i], branch, mode) && instance_fields_valid(f, directory, instance, mode)) continue;
        if (!branch[0]) copy_text(branch, sizeof(branch), r->names[i]);
        store_make_safe(branch); store_make_safe(directory);
        hydra_text_format(out, "R\tmalformed-state\t%s\t%s\texact\thydra state verify\n", branch, directory);
    }
}

static bool process_exists(const char *digits) {
    char *end;
    long value;
    errno = 0;
    value = strtol(digits, &end, 10);
    if (errno || *end || value > INT_MAX) return false;
    return kill((pid_t)value, 0) == 0;
}

/* A lock whose owner, a process on this machine, is gone. */
static bool lock_stale(const struct store_location *where, const char *directory) {
    char pid[STORE_TEXT], host[STORE_TEXT];
    store_first_line_at(directory, "/pid", pid, sizeof(pid));
    store_first_line_at(directory, "/host", host, sizeof(host));
    if (!pid[0] || strspn(pid, "0123456789") != strlen(pid) || strcmp(host, where->host)) return false;
    return !process_exists(pid);
}

struct lock_walk { const struct store_location *where; struct hydra_text *out; };

static void lock_visit(const char *path, const char *name, const struct stat *info, void *context) {
    struct lock_walk *w = context;
    char safe[STORE_PATH];
    size_t length = strlen(name);
    if (!S_ISDIR(info->st_mode) || length < 5U || strcmp(name + length - 5U, ".lock") || !lock_stale(w->where, path)) return;
    copy_text(safe, sizeof(safe), path);
    store_make_safe(safe);
    hydra_text_format(w->out, "R\tstale-lock\t%s\t%s\texact\thydra doctor\n", name, safe);
}

static void stale_locks(const struct store_location *where, struct hydra_text *out) {
    struct lock_walk w = {where, out};
    char directory[STORE_PATH];
    store_path_join(directory, sizeof(directory), where->home, "/locks");
    store_walk(directory, true, lock_visit, &w);
}

/* The directory part of a path, as dirname prints it. */
static void parent_of(const char *path, char *out, size_t size) {
    size_t length = strlen(path);
    while (length > 1U && path[length - 1U] == '/') length--;
    while (length && path[length - 1U] != '/') length--;
    while (length > 1U && path[length - 1U] == '/') length--;
    if (!length) { copy_text(out, size, "."); return; }
    (void)snprintf(out, size, "%.*s", (int)length, path);
}

struct leftover_walk { const struct reader *reader; bool found; };

static void leftover_visit(const char *path, const char *name, const struct stat *info, void *context) {
    struct leftover_walk *w = context;
    char record[STORE_PATH];
    (void)info;
    if (strncmp(name, "head_", 5) || !store_valid_id(name) || !store_is_directory(path)) return;
    store_path_child(record, sizeof(record), w->reader->heads_dir, name);
    if (!store_is_directory(record)) w->found = true;
}

/* Whether a head_<id> directory under the project's worktree root has no head
 * record. Only such a directory can be a leftover worktree. */
static bool leftovers_possible(const struct reader *r) {
    struct leftover_walk w = {r, false};
    char root[STORE_PATH] = "", parent[STORE_PATH];
    if (!r->project[0] || !store_is_directory(r->project_dir) || !r->where->common[0]) return false;
    store_first_line_at(r->where->common, "/hydra/worktree-root", root, sizeof(root));
    if (!root[0] && r->where->toplevel[0]) {
        parent_of(r->where->toplevel, parent, sizeof(parent));
        store_path(root, sizeof(root), "%s/.hydra-worktrees/%s", parent, r->project);
    }
    store_list(root, leftover_visit, &w);
    return w.found;
}

/* ---- workflow runs ------------------------------------------------------- */

static void mix_bytes(unsigned long long *hash, const void *bytes, size_t length) {
    const unsigned char *at = bytes;
    while (length--) { *hash ^= *at++; *hash *= 1099511628211ULL; }
}

/* Folds a file's or directory's change stamp into a hash; a missing one
 * counts as itself, so its appearance is a change too. */
static void mix_stamp(unsigned long long *hash, const char *directory, const char *name) {
    struct store_stamp stamp;
    char path[STORE_PATH];
    long long fields[5];
    store_path_join(path, sizeof(path), directory, name);
    (void)store_stamp(path, &stamp);
    fields[0] = (long long)stamp.device; fields[1] = (long long)stamp.inode; fields[2] = (long long)stamp.size;
    fields[3] = (long long)stamp.seconds; fields[4] = (long long)stamp.nanoseconds;
    mix_bytes(hash, name, strlen(name) + 1U);
    mix_bytes(hash, fields, sizeof(fields));
}

static void mix_child(const char *path, const char *name, const struct stat *info, void *context) {
    (void)info;
    mix_bytes(context, name, strlen(name) + 1U);
    mix_stamp(context, path, "");
}

static bool run_ended(const char *directory) {
    char state[STORE_TEXT];
    store_first_line_at(directory, "/state", state, sizeof(state));
    return !strcmp(state, "succeeded") || !strcmp(state, "failed") || !strcmp(state, "cancelled");
}

static void run_visit(const char *path, const char *name, const struct stat *info, void *context) {
    struct store_runs *runs = context;
    char directory[STORE_PATH];
    (void)info;
    if (strncmp(name, "run_", 4)) return;
    runs->count++;
    if (!run_ended(path)) runs->settled = false;
    mix_bytes(&runs->graphs, name, strlen(name) + 1U);
    mix_stamp(&runs->graphs, path, "/graph.tsv");
    mix_bytes(&runs->records, name, strlen(name) + 1U);
    mix_stamp(&runs->records, path, "");
    mix_stamp(&runs->records, path, "/state");
    mix_bytes(&runs->states, name, strlen(name) + 1U);
    mix_stamp(&runs->states, path, "/state");
    mix_stamp(&runs->records, path, "/graph.tsv");
    mix_stamp(&runs->records, path, "/steps");
    mix_stamp(&runs->records, path, "/retirement");
    store_path_join(directory, sizeof(directory), path, "/steps");
    store_list(directory, mix_child, &runs->records);
    store_path_join(directory, sizeof(directory), path, "/retirement");
    store_list(directory, mix_child, &runs->records);
}

void store_runs(const struct store_location *where, struct store_runs *runs) {
    struct reader r;
    char directory[STORE_PATH];
    memset(&r, 0, sizeof(r));
    memset(runs, 0, sizeof(*runs));
    r.where = where;
    store_reader_locate(&r);
    copy_text(runs->project, sizeof(runs->project), r.project);
    runs->settled = true;
    runs->graphs = runs->records = runs->states = 1469598103934665603ULL;
    if (!r.project[0]) return;
    store_path_join(directory, sizeof(directory), r.project_dir, "/workflows/runs");
    store_list(directory, run_visit, runs);
}

/* ---- the snapshot ------------------------------------------------------- */

static void read_notifications(const struct reader *r, struct store_snapshot *s) {
    FILE *file;
    char *line = NULL;
    size_t capacity = 0;
    /* Outside a repository the file is named by an empty directory. */
    if (r->where->common[0]) store_path_join(s->notification_source, sizeof(s->notification_source), r->where->common, "/hydra/notifications");
    else copy_text(s->notification_source, sizeof(s->notification_source), "/notifications");
    file = store_has_bytes(s->notification_source) ? fopen(s->notification_source, "rb") : NULL;
    while (file && getline(&line, &capacity, file) >= 0) {
        char *save = NULL, *word;
        size_t fields = 0;
        for (word = strtok_r(line, " \t\n", &save); word; word = strtok_r(NULL, " \t\n", &save)) fields++;
        if (fields == 3U) s->notifications++;
    }
    free(line);
    if (file) fclose(file);
    store_make_safe(s->notification_source);
}

static bool heads_add(struct store_snapshot *s, size_t *capacity) {
    if (s->head_count < *capacity) return true;
    {
        size_t next = *capacity ? *capacity * 2U : 16U;
        struct store_head *grown = realloc(s->heads, next * sizeof(*grown));
        if (!grown) return false;
        s->heads = grown; *capacity = next;
    }
    return true;
}

static bool read_heads(const struct reader *r, struct store_snapshot *s) {
    size_t capacity = 0, i;
    for (i = 0; i < r->count; i++) {
        char directory[STORE_PATH], record[STORE_TEXT * 8];
        store_path_child(directory, sizeof(directory), r->heads_dir, r->names[i]);
        if (!store_head_record(&r->files[i], directory, record, sizeof(record))) continue;
        if (!heads_add(s, &capacity)) return false;
        store_head_read(r, s->state_source, record, &s->heads[s->head_count]);
        /* A record of spaces alone names no branch and is not a row. */
        if (!s->heads[s->head_count].branch[0]) continue;
        if (strcmp(s->heads[s->head_count].mode, "headless")) s->interactive = true;
        s->head_count++;
    }
    return true;
}

bool store_read(const struct store_location *where, struct store_cache *cache, struct store_snapshot *snapshot) {
    struct reader r;
    struct hydra_text findings = {0};
    bool ok;
    memset(&r, 0, sizeof(r));
    memset(snapshot, 0, sizeof(*snapshot));
    r.where = where; r.cache = cache;
    store_reader_locate(&r);
    copy_text(snapshot->state_source, sizeof(snapshot->state_source), r.project_dir);
    store_make_safe(snapshot->state_source);
    read_notifications(&r, snapshot);
    ok = store_reader_list(&r) && read_heads(&r, snapshot);
    if (ok) {
        invalid_heads(&r, &findings);
        stale_locks(where, &findings);
        snapshot->leftovers = leftovers_possible(&r);
        ok = !findings.failed;
    }
    snapshot->findings = findings.bytes; snapshot->findings_length = findings.length;
    store_reader_free(&r);
    if (!ok) store_snapshot_free(snapshot);
    return ok;
}

void store_snapshot_free(struct store_snapshot *snapshot) {
    free(snapshot->heads); free(snapshot->findings);
    memset(snapshot, 0, sizeof(*snapshot));
}

/* ---- rows --------------------------------------------------------------- */

static bool session_live(const char *sessions, const char *name) {
    size_t length = strlen(name);
    while (length && *sessions) {
        size_t line = strcspn(sessions, "\n");
        if (line == length && !memcmp(sessions, name, length)) return true;
        sessions += line + (sessions[line] == '\n');
    }
    return false;
}

static void write_head(const struct store_snapshot *s, const struct store_head *h, const char *sessions,
                       store_diff_fn *diff, void *context, FILE *out) {
    const char *status = session_live(sessions, h->live_key) ? "active" : "dead", *liveness = "stopped";
    char changed[16] = "0";
    unsigned count;
    if (!strcmp(h->mode, "headless")) { status = "active"; liveness = "unavailable"; }
    else if (!strcmp(status, "active")) liveness = "live";
    if (h->worktree[0] && diff) {
        if (diff(context, h->worktree, &count)) snprintf(changed, sizeof(changed), "%u", count);
        else copy_text(changed, sizeof(changed), "-");
    }
    fprintf(out, "H\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%s\t%u\t%u\t%s\t%s\t%s\t%s\t%s\t%s\t%u\t%s\t%s\t%s\t%s\t%s\n",
            h->branch, h->session, h->profile, h->group, h->pr, status, liveness,
            h->declared, h->observed, h->confidence, h->instance,
            h->events, h->signals, h->messages, h->claims, h->scopes, h->queue, h->resources, changed, h->gates, h->approved,
            h->desired, h->source, h->head_id, h->adapter, h->adapter_confidence, h->adapter_source,
            s->notifications, s->notification_source, h->mode, h->agent_exit, h->waiting, h->waiting_reply);
    if (!strcmp(status, "dead")) fprintf(out, "R\tdead-session\t%s\t%s\texact\thydra doctor\n", h->branch, s->state_source);
    if (h->extra) fprintf(out, "R\tmalformed-state\t%s\t%s\texact\thydra state verify\n", h->branch, s->state_source);
    if (!strcmp(h->desired, "stopping") && h->head_dir[0]) {
        fprintf(out, "R\tteardown-failure\t%s\t%s/desired-state\texact\thydra worktree doctor status\n", h->branch, h->source);
        fprintf(out, "R\tinterrupted-lifecycle\t%s\t%s/desired-state\texact\thydra lifecycle %s\n", h->branch, h->source, h->branch);
    }
}

bool store_write(const struct store_snapshot *snapshot, const char *sessions, store_diff_fn *diff, void *context,
                 const char *extra_rows, FILE *out) {
    size_t i;
    fputs("HYDRA_TUI\t2\n", out);
    for (i = 0; i < snapshot->head_count; i++) write_head(snapshot, &snapshot->heads[i], sessions ? sessions : "", diff, context, out);
    if (snapshot->findings_length) (void)fwrite(snapshot->findings, 1, snapshot->findings_length, out);
    if (extra_rows) fputs(extra_rows, out);
    return !ferror(out) && fflush(out) == 0;
}
