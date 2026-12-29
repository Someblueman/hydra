#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "text.h"
#include "store_internal.h"
#include <dirent.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>

/* What the records say of one head, and of its agent profile. */

/* Splits on runs of spaces as `read` does with IFS=' ': the first capacity
 * words, then whatever follows them without its trailing spaces. */
static size_t split_words(char *text, char **words, size_t capacity, char **rest) {
    size_t count = 0, end;
    while (*text == ' ') text++;
    while (*text && count < capacity) {
        words[count++] = text;
        while (*text && *text != ' ') text++;
        if (*text) *text++ = '\0';
        while (*text == ' ') text++;
    }
    end = strlen(text);
    while (end && text[end - 1] == ' ') text[--end] = '\0';
    *rest = text;
    return count;
}

/* The second field of a record as awk splits it, on spaces and tabs. */
static void second_field(const char *record, char *out, size_t size) {
    size_t length;
    record += strspn(record, " \t");
    record += strcspn(record, " \t");
    record += strspn(record, " \t");
    length = strcspn(record, " \t");
    (void)snprintf(out, size, "%.*s", (int)length, record);
}

/* The first directory, in glob order, that records this branch: stopped and
 * malformed records included. */
static size_t branch_directory(const struct reader *r, const char *branch) {
    size_t i;
    for (i = 0; branch[0] && i < r->count; i++) if (!strcmp(r->branches[i], branch)) return i;
    return NO_HEAD;
}

static void dash_field(struct head_files *f, const char *directory, enum head_field field, char *out, size_t size) {
    (void)store_head_line(f, directory, field, out, size);
    if (!out[0]) copy_text(out, size, "-");
}

/* An active head's record as one line: branch session profile group
 * created-at dependencies pr. False for a stopped or incomplete record. */
bool store_head_record(struct head_files *f, const char *directory, char *record, size_t size) {
    char state[STORE_TEXT], branch[STORE_TEXT], session[STORE_TEXT];
    char profile[STORE_TEXT], group[STORE_TEXT], created[STORE_TEXT], needs[STORE_TEXT], pr[STORE_TEXT];
    (void)store_head_line(f, directory, F_DESIRED, state, sizeof(state));
    if (strcmp(state, "running") && strcmp(state, "headless") && strcmp(state, "stopping")) return false;
    (void)store_head_line(f, directory, F_BRANCH, branch, sizeof(branch));
    (void)store_head_line(f, directory, F_SESSION, session, sizeof(session));
    if (!branch[0] || !session[0]) return false;
    dash_field(f, directory, F_PROFILE, profile, sizeof(profile));
    dash_field(f, directory, F_GROUP, group, sizeof(group));
    dash_field(f, directory, F_CREATED, created, sizeof(created));
    dash_field(f, directory, F_DEPENDENCIES, needs, sizeof(needs));
    dash_field(f, directory, F_PR, pr, sizeof(pr));
    (void)snprintf(record, size, "%s %s %s %s %s %s %s", branch, session, profile, group, created, needs, pr);
    return true;
}

/* Binds the row to the directory its branch selects. A directory whose name
 * is not a valid identity keeps the name and no location; one that no longer
 * records the branch is dropped. */
static void head_bind(const struct reader *r, struct store_head *h, const char *record, struct head_files **f) {
    char first[STORE_TEXT], recorded[STORE_TEXT];
    (void)snprintf(first, sizeof(first), "%.*s", (int)strcspn(record + strspn(record, " "), " "),
                   record + strspn(record, " "));
    copy_text(h->mode, sizeof(h->mode), "interactive");
    {
        size_t at = branch_directory(r, first);
        if (at == NO_HEAD) return;
        copy_text(h->head_id, sizeof(h->head_id), r->names[at]);
        if (r->project[0] && store_valid_id(h->head_id))
            store_path(h->head_dir, sizeof(h->head_dir), "%s/projects/%s/heads/%s", r->where->state_root, r->project, h->head_id);
        if (!h->head_dir[0]) return;
        *f = &r->files[at];
    }
    (void)store_head_line(*f, h->head_dir, F_BRANCH, recorded, sizeof(recorded));
    if (strcmp(recorded, h->branch)) { h->head_id[0] = '\0'; h->head_dir[0] = '\0'; return; }
    if (!strcmp(store_mode_at(&(*f)->mode, h->head_dir)->first, "headless")) copy_text(h->mode, sizeof(h->mode), "headless");
}

static bool all_digits(const char *text, size_t length) {
    size_t i;
    for (i = 0; i < length; i++) if (text[i] < '0' || text[i] > '9') return false;
    return length > 0;
}

/* The status in an instance's agent-exit record, "<status> <epoch>" that the
 * head launcher writes when the agent leaves; "-" for none or another form. */
static void agent_exit(const char *directory, char *out, size_t size) {
    char line[STORE_TEXT];
    const char *space;
    size_t status;
    store_first_line_at(directory, "/agent-exit", line, sizeof(line));
    space = strchr(line, ' ');
    status = space ? (size_t)(space - line) : 0U;
    if (!space || status > 3U || !all_digits(line, status) || !all_digits(space + 1, strlen(space + 1))) {
        copy_text(out, size, "-");
        return;
    }
    (void)snprintf(out, size, "%.*s", (int)status, line);
}

/* Takes a line of the waiting record apart: since, kind, key and detail. */
static bool waiting_fields(char *line, char *field[4]) {
    size_t i;
    for (i = 0, field[0] = line; i < 3U && (field[i + 1U] = strchr(field[i], '\t')) != NULL; i++) *field[i + 1U]++ = '\0';
    if (i < 3U || strlen(field[0]) > 10U || field[0][0] == '0' || !all_digits(field[0], strlen(field[0]))) return false;
    return !strcmp(field[1], "turn") || !strcmp(field[1], "permission") || !strcmp(field[1], "question");
}

/* How a wait can be answered, as src/fleet/state/lifecycle.c
 * decides it: `decision` or `answers` while the hook that announced it stays
 * for an answer, `prompt` for a turn Claude Code's hooks ended, else
 * `terminal`. */
static const char *wait_reply(const char *directory, char *const field[4]) {
    char path[STORE_PATH], line[STORE_TEXT];
    const char *sum = strrchr(field[2], '/');
    if (!strcmp(field[1], "turn")) return strcmp(field[2], "turn") ? "terminal" : "prompt";
    store_path(path, sizeof(path), "/requests/%s-%s/listener", field[0], sum ? sum + 1 : field[2]);
    store_first_line_at(directory, path, line, sizeof(line));
    if (line[0] == '0' || strlen(line) > 9U || !all_digits(line, strlen(line)) || kill((pid_t)atol(line), 0) != 0) return "terminal";
    return strcmp(field[1], "question") ? "decision" : "answers";
}

/* The first question or permission among the lines, else a finished turn
 * unless an outcome was declared; h keeps its "-" when nothing waits. */
static void first_wait(FILE *file, const char *directory, struct store_head *h) {
    char *line = NULL;
    size_t capacity = 0;
    while (getline(&line, &capacity, file) >= 0) {
        char *field[4];
        bool turn;
        line[strcspn(line, "\n")] = '\0';
        if (!waiting_fields(line, field)) continue;
        turn = !strcmp(field[1], "turn");
        if (turn && (h->declared[0] || h->waiting[0] != '-')) continue;
        (void)snprintf(h->waiting, sizeof(h->waiting), "%s %s %s", field[1], field[0], field[3]);
        (void)snprintf(h->waiting_reply, sizeof(h->waiting_reply), "%s %s", wait_reply(directory, field), field[2]);
        if (!turn) break;
    }
    free(line);
}

/* What the current instance's agent waits for, from its `waiting` record
 * (src/fleet/waiting writes it; src/fleet/state/lifecycle.c reads it the same
 * way): the first question or permission, else a finished turn unless an
 * outcome was declared, as "<kind> <epoch> <detail>", and how it can be
 * answered. "-" for nothing, and once the agent has exited. */
static void agent_waiting(const char *directory, struct store_head *h) {
    char path[STORE_PATH];
    FILE *file;
    copy_text(h->waiting, sizeof(h->waiting), "-");
    copy_text(h->waiting_reply, sizeof(h->waiting_reply), "-");
    store_path_join(path, sizeof(path), directory, "/agent-exit");
    if (store_is_file(path)) return;
    store_path_join(path, sizeof(path), directory, "/waiting");
    if (!store_is_file(path) || !(file = fopen(path, "rb"))) return;
    first_wait(file, directory, h);
    (void)fclose(file);
    store_make_safe(h->waiting);
    store_make_safe(h->waiting_reply);
}

/* What the current instance declared and what Hydra observed of it. */
static void head_instance(struct store_head *h, struct head_files *f) {
    char directory[STORE_PATH], value[STORE_TEXT];
    (void)store_head_line(f, h->head_dir, F_CURRENT, h->instance, sizeof(h->instance));
    if (!store_head_line(f, h->head_dir, F_DESIRED, h->desired, sizeof(h->desired))) copy_text(h->desired, sizeof(h->desired), "unavailable");
    if (store_head_line(f, h->head_dir, F_PROFILE, value, sizeof(value))) copy_text(h->profile, sizeof(h->profile), value);
    store_path(directory, sizeof(directory), "%s/instances/%s", h->head_dir, h->instance);
    if (!store_is_directory(directory)) return;
    (void)store_instance_line(f, directory, I_DECLARED, h->declared, sizeof(h->declared));
    if (!store_instance_line(f, directory, I_OBSERVED, h->observed, sizeof(h->observed))) copy_text(h->observed, sizeof(h->observed), "unavailable");
    if (!store_instance_line(f, directory, I_CONFIDENCE, h->confidence, sizeof(h->confidence))) copy_text(h->confidence, sizeof(h->confidence), "unavailable");
    agent_exit(directory, h->agent_exit, sizeof(h->agent_exit));
    agent_waiting(directory, h);
}

/* Queue entries naming the branch: *.queue files with a `branch=` line for it. */
static unsigned queue_entries(const char *directory, const char *branch) {
    DIR *stream = store_is_directory(directory) ? opendir(directory) : NULL;
    struct dirent *entry;
    char wanted[STORE_TEXT + 8];
    unsigned count = 0;
    if (!stream) return 0;
    (void)snprintf(wanted, sizeof(wanted), "branch=%s", branch);
    while ((entry = readdir(stream)) != NULL) {
        char path[STORE_PATH];
        size_t length = strlen(entry->d_name);
        if (entry->d_name[0] == '.' || length < 6U || strcmp(entry->d_name + length - 6U, ".queue")) continue;
        store_path_child(path, sizeof(path), directory, entry->d_name);
        if (store_lines_equal(path, wanted)) count++;
    }
    closedir(stream);
    return count;
}

static unsigned head_resources(const struct reader *r, const char *head) {
    char directory[STORE_PATH], path[STORE_PATH], value[STORE_TEXT];
    unsigned count = 0;
    store_path(directory, sizeof(directory), "%s/resources/%s", r->project_dir, head);
    if (!store_is_directory(directory)) return 0;
    store_path_join(path, sizeof(path), directory, "/ports");
    store_count_lines(path, NULL, &count, NULL);
    store_first_line_at(directory, "/compose-project", value, sizeof(value));
    if (value[0]) count++;
    store_first_line_at(directory, "/database", value, sizeof(value));
    if (value[0]) count++;
    return count;
}

/* Everything counted for a head: its events, messages, approvals and what it
 * holds in the project. */
static void head_counts(const struct reader *r, struct store_head *h) {
    char path[STORE_PATH];
    store_path_join(path, sizeof(path), h->head_dir, "/events/events.jsonl");
    store_count_events(r->cache, path, &h->events, &h->signals);
    store_path_join(path, sizeof(path), h->head_dir, "/messages/queue");
    h->messages = store_count_children(path, false);
    store_path_join(path, sizeof(path), h->head_dir, "/scopes");
    store_count_lines(path, NULL, &h->scopes, NULL);
    store_path_join(path, sizeof(path), h->head_dir, "/gates");
    h->gates = store_count_children(path, true);
    h->approved = store_count_named(path, "approved-at", NULL);
    store_path_join(path, sizeof(path), r->project_dir, "/claims");
    h->claims = store_count_named(path, "owner-head", h->head_id);
    h->resources = head_resources(r, h->head_id);
    h->queue = queue_entries(r->queue_dir, h->branch);
    store_first_line_at(h->head_dir, "/worktree", path, sizeof(path));
    if (store_is_directory(path)) copy_text(h->worktree, sizeof(h->worktree), path);
}

/* ---- agent profiles ----------------------------------------------------- */

static bool profile_named(const char *name) {
    return name[0] && strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_-") == strlen(name);
}

static bool profile_builtin(const char *name) {
    static const char *const names[] = {"none", "claude", "codex", "cursor", "agy", "opencode", "copilot", "aider", "gemini"};
    size_t i;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) if (!strcmp(name, names[i])) return true;
    return false;
}

static bool profile_file(const char *home, const char *name, const char *file) {
    char path[STORE_PATH];
    store_path(path, sizeof(path), "%s/profiles/%s/%s", home, name, file);
    return store_is_file(path);
}

static bool profile_exists(const char *home, const char *name) {
    if (profile_file(home, name, "adapter.json")) return false;
    if (profile_builtin(name)) return true;
    return profile_named(name) && profile_file(home, name, "executable");
}

static const char *builtin_confidence(const char *name) {
    static const char *const verified[] = {"claude", "codex", "agy", "cursor", "opencode"};
    size_t i;
    for (i = 0; i < sizeof(verified) / sizeof(verified[0]); i++) if (!strcmp(name, verified[i])) return "verified-local-help";
    return !strcmp(name, "none") ? "exact" : "launch-only";
}

/* One recorded field of a profile; "unavailable" when it has none. */
static void profile_field(const char *home, const char *name, const char *field, char *out, size_t size) {
    char path[STORE_PATH];
    copy_text(out, size, "unavailable");
    if (!profile_named(name) || profile_file(home, name, "adapter.json")) return;
    if (profile_file(home, name, "executable")) {
        if (!profile_file(home, name, field)) return;
        store_path(path, sizeof(path), "%s/profiles/%s/%s", home, name, field);
        (void)store_first_line(path, out, size);
    } else if (profile_builtin(name)) {
        copy_text(out, size, !strcmp(field, "adapter") ? "none" : builtin_confidence(name));
    }
}

static void head_adapter(const struct reader *r, struct store_head *h) {
    const char *home = r->where->home;
    copy_text(h->adapter_source, sizeof(h->adapter_source), "hydra capabilities --json");
    if (!strcmp(h->profile, "-") || !strcmp(h->profile, "none")) {
        copy_text(h->adapter, sizeof(h->adapter), "none");
        copy_text(h->adapter_confidence, sizeof(h->adapter_confidence), "exact");
    } else if (profile_exists(home, h->profile)) {
        profile_field(home, h->profile, "adapter", h->adapter, sizeof(h->adapter));
        profile_field(home, h->profile, "confidence", h->adapter_confidence, sizeof(h->adapter_confidence));
        if (profile_file(home, h->profile, "executable"))
            store_path(h->adapter_source, sizeof(h->adapter_source), "%s/profiles/%s", home, h->profile);
        store_make_safe(h->adapter); store_make_safe(h->adapter_confidence); store_make_safe(h->adapter_source);
    } else {
        copy_text(h->adapter, sizeof(h->adapter), "unavailable");
        copy_text(h->adapter_confidence, sizeof(h->adapter_confidence), "unavailable");
    }
}

/* One row from an active head's record. */
void store_head_read(const struct reader *r, const char *state_source, char *record, struct store_head *h) {
    char *words[7] = {"", "", "", "", "", "", ""}, *rest = "";
    char whole[STORE_TEXT * 8];
    struct head_files local, *files = &local;
    memset(&local, 0, sizeof(local));
    memset(h, 0, sizeof(*h));
    copy_text(whole, sizeof(whole), record);
    second_field(whole, h->live_key, sizeof(h->live_key));
    (void)split_words(record, words, 7, &rest);
    copy_text(h->branch, sizeof(h->branch), words[0]);
    copy_text(h->session, sizeof(h->session), words[1]);
    copy_text(h->profile, sizeof(h->profile), words[2][0] ? words[2] : "-");
    copy_text(h->group, sizeof(h->group), words[3]);
    copy_text(h->pr, sizeof(h->pr), words[6]);
    h->extra = rest[0] != '\0';
    copy_text(h->observed, sizeof(h->observed), "unavailable");
    copy_text(h->confidence, sizeof(h->confidence), "unavailable");
    copy_text(h->desired, sizeof(h->desired), "unavailable");
    copy_text(h->agent_exit, sizeof(h->agent_exit), "-");
    copy_text(h->waiting, sizeof(h->waiting), "-");
    copy_text(h->waiting_reply, sizeof(h->waiting_reply), "-");
    copy_text(h->source, sizeof(h->source), state_source);
    /* A head bound to no directory reads the paths its empty directory
     * names, once each, through a scratch set of records. */
    head_bind(r, h, whole, &files);
    if (h->head_id[0]) {
        head_instance(h, files);
        head_counts(r, h);
        copy_text(h->source, sizeof(h->source), h->head_dir);
        store_make_safe(h->source);
    }
    store_files_clear(&local);
    head_adapter(r, h);
}
