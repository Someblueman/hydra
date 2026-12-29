#include "fleet/plan/plan.h"
#include "fleet/support/process.h"
#include "fleet/workflow/workflow_attention_internal.h"
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define WA_RUNS 32U
#define WA_STEPS 512U
#define WA_ITEMS 512U
struct wa_entry { char id[96]; int64_t changed; bool live; };

bool
wa_id(const char *s, const char *prefix)
{
    size_t          i, n = strlen(prefix);
    if (!s || strncmp(s, prefix, n) || !s[n])
        return false;
    for (i = n; s[i]; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
            return false;
    return true;
}
bool
wa_reg(const char *p)
{
    struct stat     st;
    return !lstat(p, &st) && S_ISREG(st.st_mode);
}
bool
wa_directory(const char *p)
{
    struct stat     st;
    return !lstat(p, &st) && S_ISDIR(st.st_mode);
}
static bool
absent(const char *p)
{
    struct stat     st;
    return lstat(p, &st) && errno == ENOENT;
}
static char *
scalar(const char *p)
{
    char           *s, *n;
    if (!wa_reg(p) || !(s = f_read(p, 4096)))
        return NULL;
    n = strchr(s, '\n');
    if (n) {
        *n = 0;
        if (n[1]) {
            free(s);
            return NULL;
        }
    } return s;
}
char *
wa_scalar_at(const char *directory, const char *name)
{
    char path[F_PATH];
    return f_path(path, sizeof(path), directory, name) ? NULL : scalar(path);
}
static void
nullable(json_object * o, const char *k, const char *v)
{
    json_object_object_add(o, k, v && *v ? json_object_new_string(v) : json_object_new_null());
}
bool
wa_number(const char *s, int64_t * out)
{
    char           *e;
    uintmax_t       n;
    size_t          i;
    if (!s || !*s)
        return false;
    for (i = 0; s[i]; i++)
        if (s[i] < '0' || s[i] > '9')
            return false;
    errno = 0;
    n = strtoumax(s, &e, 10);
    if (errno == ERANGE || *e || n > INT64_MAX)
        return false;
    *out = (int64_t) n;
    return true;
}
bool
wa_binding_identity_ok(const char *p, const char *head, const char *instance)
{
    char *s, *line, *save = NULL;
    unsigned heads = 0, instances = 0;
    bool head_ok = false, instance_ok = false;
    if (!wa_reg(p) || (s = f_read(p, F_LIMIT)) == NULL) return false;
    for (line = strtok_r(s, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = 0;
        if (!strcmp(line, "head")) {
            heads++;
            head_ok = heads == 1 && !strcmp(tab + 1, head);
        } else if (!strcmp(line, "instance")) {
            instances++;
            instance_ok = instances == 1 && !strcmp(tab + 1, instance);
        }
    }
    free(s);
    return heads == 1 && instances == 1 && head_ok && instance_ok;
}
char    *
wa_pair_value(const char *p, const char *key)
{
    char           *s, *line, *save = NULL, *value = NULL;
    if (!wa_reg(p) || !(s = f_read(p, F_LIMIT)))
        return NULL;
    for (line = strtok_r(s, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char           *tab = strchr(line, '\t');
        if (tab && (size_t) (tab - line) == strlen(key) && !strncmp(line, key, strlen(key))) {
            value = strdup(tab + 1);
            break;
        }
    }
    free(s);
    return value;
}
static bool
hash_text(const char *text, char digest[65])
{
    size_t length = strlen(text);
    if (!length || text[length - 1] != '\n') return false;
    length--;
    if (length != 40 && length != 64) return false;
    for (size_t i = 0; i < length; i++)
        if (!((text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f'))) return false;
    memcpy(digest, text, length); digest[length] = 0;
    return true;
}
bool
wa_git_hash(const char *path, char digest[65])
{
    char           *argv[] = {"git", "hash-object", (char *)path, NULL};
    struct f_capture cap = {0};
    bool            ok = !f_run(argv, NULL, 0, 30, &cap) && !cap.status && cap.out;
    if (ok) ok = hash_text(cap.out, digest);
    f_capture_free(&cap);
    return ok;
}
static bool
head_storage(struct wa *w, char project_dir[F_PATH], char project_path[F_PATH], char heads[F_PATH], DIR **dir)
{
    if (f_path(project_dir, F_PATH, w->root, "projects") || f_path(project_path, F_PATH, project_dir, w->project) ||
        f_path(heads, F_PATH, project_path, "heads") || !wa_directory(heads)) return false;
    *dir = opendir(heads);
    return *dir != NULL;
}
static bool
head_candidate(const char *heads, const char *name, const char *requested, char resolved[F_PATH], char **instance_out)
{
    char path[F_PATH], branch[F_PATH], *branch_value, *instance;
    if (f_path(path, sizeof(path), heads, name) || !wa_directory(path) ||
        f_path(branch, sizeof(branch), path, "branch") || !(branch_value = scalar(branch))) return false;
    if (strcmp(name, requested) && strcmp(branch_value, requested)) {
        free(branch_value);
        return false;
    }
    free(branch_value);
    if (f_path(branch, sizeof(branch), path, "current-instance") || !(instance = scalar(branch))) return false;
    snprintf(resolved, F_PATH, "%s", name);
    *instance_out = instance;
    return true;
}
char *
wa_head_instance(struct wa *w, const char *head)
{
    char resolved[F_PATH], *instance = NULL;
    return wa_head_resolve(w, head, resolved, &instance) ? instance : NULL;
}
static bool
head_scan_entry(const char *heads, const char *requested, const struct dirent *entry,
                char resolved[F_PATH], char **instance_out, bool found)
{
    char *instance = NULL;
    if (entry->d_name[0] == '.' || !wa_id(entry->d_name, "head_")) return true;
    if (!head_candidate(heads, entry->d_name, requested, resolved, &instance)) return true;
    if (found) { free(instance); return false; }
    *instance_out = instance;
    return true;
}
static bool
head_resolve_scan(DIR *dir, const char *heads, const char *requested, char resolved[F_PATH], char **instance_out)
{
    bool found = false;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (!head_scan_entry(heads, requested, entry, resolved, instance_out, found)) return false;
        if (!*instance_out) continue;
        found = true;
    }
    return found;
}
bool
wa_head_resolve(struct wa *w, const char *requested, char resolved[F_PATH], char **instance_out)
{
    char project_dir[F_PATH], project_path[F_PATH], heads[F_PATH];
    DIR *dir;
    bool found;
    if (instance_out) *instance_out = NULL;
    if (!requested || !head_storage(w, project_dir, project_path, heads, &dir)) return false;
    found = head_resolve_scan(dir, heads, requested, resolved, instance_out);
    closedir(dir);
    return found;
}
static void
route(json_object * o, const char *kind, const char *run, const char *step, const char *attempt, bool nav)
{
    json_object    *r = json_object_new_object();
    f_string_add(r, "kind", kind);
    nullable(r, "run_id", run);
    nullable(r, "step_id", step);
    nullable(r, "attempt_id", attempt);
    json_object_object_add(r, "navigable", json_object_new_boolean(nav));
    json_object_object_add(r, "read_only", json_object_new_boolean(true));
    json_object_object_add(r, "fresh_action", json_object_new_boolean(false));
    json_object_object_add(o, "route", r);
}
json_object *
wa_add(struct wa *w, const char *kind, const char *reason, const char *run, const char *step, const char *attempt, const char *head, const char *instance, const char *request, const char *binding, const char *fresh, const char *next, json_object * semantic, bool nav){
    json_object    *o = json_object_new_object(), *rev = json_object_new_object();
    if (json_object_array_length(w->items) >= WA_ITEMS) {
        w->truncated = true;
        w->partial = true;
        json_object_put(o);
        json_object_put(rev);
        return NULL;
    }
    f_string_add(o, "kind", kind);
    f_string_add(o, "source", "workflow records");
    f_string_add(o, "reason", reason);
    f_string_add(o, "next_action", next);
    nullable(o, "project_id", w->project);
    nullable(o, "run_id", run);
    nullable(o, "step_id", step);
    nullable(o, "attempt_id", attempt);
    nullable(o, "head_id", head);
    nullable(o, "current_instance", instance);
    nullable(o, "request_id", request);
    nullable(o, "binding", binding);
    f_string_add(o, "freshness", fresh);
    json_object_object_add(o, "accepted", json_object_new_boolean(false));
    /* Presentation only: the label names the workflow and is not part of the
     * semantic revision or identity, so relabelling never resurfaces an item. */
    nullable(o, "label", w->label);
    f_string_add(rev, "kind", kind);
    nullable(rev, "project_id", w->project);
    nullable(rev, "run_id", run);
    nullable(rev, "step_id", step);
    nullable(rev, "attempt_id", attempt);
    nullable(rev, "head_id", head);
    nullable(rev, "current_instance", instance);
    nullable(rev, "request_id", request);
    nullable(rev, "binding", binding);
    { json_object *stable = semantic ? plan_canonical(semantic) : json_object_new_null();
        if (!stable && semantic) {
            json_object_put(o); json_object_put(rev); w->partial = true;
            return NULL;
        }
        json_object_object_add(rev, "semantic", stable);
    }
    f_string_add(o, "revision", json_object_to_json_string_ext(rev, JSON_C_TO_STRING_PLAIN));
    json_object_put(rev);
    route(o, !strcmp(kind, "result") || !strcmp(kind, "failure") ? "workflow-evidence" : "workflow-request",
          run, step, attempt, nav);
    json_object_array_add(w->items, o);
    return o;
}
static void
run_step(struct wa *w, const char *run, const char *rd, const char *name, const char *sd, bool resolved)
{
    char p[F_PATH], *s;
    s = wa_scalar_at(sd, "state");
    if (!resolved && wa_step_failed(s)) wa_failure(w, run, rd, name, sd, s);
    if (f_path(p, sizeof(p), sd, "request-id")) {
        wa_unknown(w, "path_unavailable", run, name, NULL, NULL, NULL, NULL, NULL, NULL);
        free(s);
        return;
    }
    if (wa_reg(p)) wa_request(w, run, rd, name, sd);
    else if (s && !strcmp(s, "waiting-approval")) wa_unknown(w, "missing_request", run, name, NULL, NULL, NULL, NULL, NULL, NULL);
    if (s && !strcmp(s, "succeeded")) wa_result(w, run, rd, name, sd);
    free(s);
}
static void
run_steps(struct wa *w, const char *run, const char *rd, const char *sp, DIR *d, bool resolved)
{
    char            sd[F_PATH];
    struct dirent  *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || !f_name(e->d_name))
            continue;
        if (w->steps >= WA_STEPS) {
            w->truncated = true;
            w->partial = true;
            break;
        }
        w->steps++;
        if (f_path(sd, sizeof(sd), sp, e->d_name) || !wa_directory(sd))
            continue;
        run_step(w, run, rd, e->d_name, sd, resolved);
    }
}
static void
run_one(struct wa *w, const char *run, const char *rd)
{
    char            sp[F_PATH];
    DIR            *d;
    size_t          failures = w->failures;
    bool            resolved;
    if (w->runs >= WA_RUNS) {
        w->truncated = true;
        w->partial = true;
        return;
    }
    w->runs++;
    free(w->label);
    w->label = wa_scalar_at(rd, "workflow-id");
    if (w->label && !f_name(w->label)) { free(w->label); w->label = NULL; }
    if (!wa_directory(rd) || f_path(sp, sizeof(sp), rd, "steps") || !wa_directory(sp) || !(d = opendir(sp))) {
        wa_unknown(w, "missing_steps", run, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        return;
    }
    resolved = wa_superseded(w, run, rd);
    run_steps(w, run, rd, sp, d, resolved);
    closedir(d);
    if (!resolved && failures == w->failures && !w->truncated) wa_run_failure(w, run, rd);
}
static json_object    *
attention_open(struct wa *w, const char *project, char runs[F_PATH], DIR **dir)
{
    char projects[F_PATH], project_dir[F_PATH], workflows[F_PATH];
    if (f_copy(w->root, sizeof(w->root), f_state_root()) || f_path(projects, sizeof(projects), w->root, "projects") || !wa_directory(projects) ||
        f_path(project_dir, sizeof(project_dir), projects, project) || !wa_directory(project_dir) ||
        f_path(workflows, sizeof(workflows), project_dir, "workflows") ||
        f_path(runs, F_PATH, workflows, "runs"))
        return f_error("workflow attention", "not_initialized", "workflow run storage is unavailable");
    /* A registered project that has never recorded a run has no run
     * storage yet: that is an exact, empty list, not an unavailable one. */
    if (absent(workflows) || (wa_directory(workflows) && absent(runs))) return NULL;
    if (!wa_directory(workflows) || !wa_directory(runs) || !(*dir = opendir(runs)))
        return f_error("workflow attention", "not_initialized", "workflow run storage is unavailable");
    return NULL;
}
/* The run directories in runs, live ones first, then the last changed: the
 * bound on the index leaves out old finished runs. */
static int
later_change(const void *left, const void *right)
{
    const struct wa_entry *a = left, *b = right;
    if (a->live != b->live) return a->live ? -1 : 1;
    if (a->changed != b->changed) return a->changed < b->changed ? 1 : -1;
    return strcmp(a->id, b->id);
}
/* In nanoseconds: many runs can change within one second. */
static int64_t
changed_at(const struct stat *st)
{
#ifdef __APPLE__
    return (int64_t) st->st_mtimespec.tv_sec * 1000000000 + st->st_mtimespec.tv_nsec;
#else
    return (int64_t) st->st_mtim.tv_sec * 1000000000 + st->st_mtim.tv_nsec;
#endif
}
static struct wa_entry *
attention_entries(const char *runs, DIR *dir, size_t *count)
{
    char p[F_PATH], *state; struct dirent *e; struct stat st;
    struct wa_entry *entries = NULL; size_t capacity = 0;
    while ((e = readdir(dir))) {
        if (!wa_id(e->d_name, "run_") || strlen(e->d_name) >= sizeof(entries->id) ||
            f_path(p, sizeof(p), runs, e->d_name) || lstat(p, &st) || !S_ISDIR(st.st_mode)) continue;
        if (*count == capacity) {
            struct wa_entry *grown = realloc(entries, (capacity = capacity ? capacity * 2 : 64) * sizeof(*entries));
            if (!grown) break;
            entries = grown;
        }
        (void)f_copy(entries[*count].id, sizeof(entries->id), e->d_name);
        state = wa_scalar_at(p, "state");
        entries[*count].live = wa_state_live(state);
        free(state);
        entries[(*count)++].changed = changed_at(&st);
    }
    if (*count) qsort(entries, *count, sizeof(*entries), later_change);
    return entries;
}
/* Runs that still go or wait come first, then the newest: the bound on runs
 * leaves out old finished ones. */
static int
more_urgent(const void *left, const void *right)
{
    const struct wa_run *a = left, *b = right;
    int order = strcmp(b->created ? b->created : "", a->created ? a->created : "");
    if (a->live != b->live) return a->live ? -1 : 1;
    return order ? order : strcmp(a->id, b->id);
}
static void
attention_scan(struct wa *w, const char *runs, DIR *dir)
{
    char p[F_PATH]; size_t count = 0;
    struct wa_entry *entries = attention_entries(runs, dir, &count);
    for (size_t i = 0; i < count; i++)
        if (!f_path(p, sizeof(p), runs, entries[i].id)) wa_index_run(w, entries[i].id, p);
    free(entries);
    if (w->indexed) qsort(w->index, w->indexed, sizeof(w->index[0]), more_urgent);
    for (size_t i = 0; i < w->indexed && !w->truncated; i++)
        if (!f_path(p, sizeof(p), runs, w->index[i].id)) run_one(w, w->index[i].id, p);
}
json_object    *
wd_attention(const char *project)
{
    struct wa       w = {0};
    char            runs[F_PATH];
    DIR            *d = NULL;
    json_object    *data, *counts;
    if (!wa_id(project, "project_")) return f_error("workflow attention", "invalid_project", "project identity is invalid");
    w.project = project;
    { json_object *error = attention_open(&w, project, runs, &d); if (error) return error; }
    w.items = json_object_new_array();
    if (d) { attention_scan(&w, runs, d); closedir(d); }
    wa_index_release(&w);
    free(w.label);
    data = json_object_new_object();
    json_object_object_add(data, "snapshot_schema_version", json_object_new_int(1));
    json_object_object_add(data, "items", w.items);
    json_object_object_add(data, "partial", json_object_new_boolean(w.partial));
    json_object_object_add(data, "truncated", json_object_new_boolean(w.truncated));
    counts = json_object_new_object();
    json_object_object_add(counts, "runs", json_object_new_int64((int64_t) w.runs));
    json_object_object_add(counts, "steps", json_object_new_int64((int64_t) w.steps));
    json_object_object_add(counts, "items", json_object_new_int64((int64_t) json_object_array_length(w.items)));
    json_object_object_add(data, "counts", counts);
    return f_success("workflow attention", data);
}
