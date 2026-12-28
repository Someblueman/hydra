#define _XOPEN_SOURCE 700
#include "fleet/workflow/workflow_statistics.h"
#include "fleet/support/files.h"
#include "fleet/workflow/workflow_drive.h"
#include "fleet/workflow/workflow_task.h"
#include "fleet/workflow/workflow_usage.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_RUNS 128U
#define MAX_RUN_STEPS 128U
#define MAX_STEPS 1024U
/* A running run whose owner last reported longer ago is stale. */
#define OWNER_FRESH_SECONDS 15
#define SCALAR 256U

/* ---- one field ----------------------------------------------------------- */

/* The first line of a record file, "-" when there is none. */
struct scalar { char text[SCALAR]; };
static const struct scalar unknown = {"-"};

static bool same(const struct scalar *a, const struct scalar *b) { return !strcmp(a->text, b->text); }
static bool linked(const char *path) { struct stat st; return !lstat(path, &st) && S_ISLNK(st.st_mode); }

/* Descriptor of a regular file that is not itself a link, or -1. */
static int open_record(const char *directory, const char *name) {
    char path[F_PATH]; struct stat st; int fd;
    if (f_path(path, sizeof(path), directory, name) || (fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)) < 0) return -1;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode)) return fd;
    close(fd); return -1;
}

/* At most SCALAR bytes are read, whatever the size of the file. A line that
 * fills them all, or that holds a tab or carriage return, is not a scalar.
 * NUL bytes are dropped, as the shell drops them. */
static struct scalar scalar(const char *directory, const char *name) {
    struct scalar value = unknown; char bytes[SCALAR]; ssize_t count; size_t used = 0; int fd = open_record(directory, name);
    if (fd < 0) return unknown;
    count = read(fd, bytes, sizeof(bytes)); close(fd);
    for (ssize_t i = 0; i < count && bytes[i] != '\n'; i++) {
        if (bytes[i] == '\t' || bytes[i] == '\r' || used == SCALAR - 1) return unknown;
        if (bytes[i]) value.text[used++] = bytes[i];
    }
    if (!used) return unknown;
    value.text[used] = '\0'; return value;
}

/* ---- the run row --------------------------------------------------------- */

/* workflow_run_owner_fresh: the process that drives the run lives and has
 * reported lately. */
static bool owner_fresh(const char *run) {
    struct wdr_run none; char path[F_PATH], pid[64], start[F_PATH], beat[64]; long reported;
    memset(&none, 0, sizeof(none));
    return !f_path(path, sizeof(path), run, "owner-pid") && !wdr_first_line(path, pid, sizeof(pid)) &&
        !f_path(start, sizeof(start), run, "owner-start") && wdr_same_process(&none, pid, start) &&
        !f_path(path, sizeof(path), run, "heartbeat-at") && !wdr_first_line(path, beat, sizeof(beat)) &&
        wdr_number(beat, &reported) && (long)time(NULL) - reported <= OWNER_FRESH_SECONDS;
}

/* When the run was verified, which counts only for a succeeded run that was
 * verified against the plan it was accepted with. */
static struct scalar verified_at(const char *run, const struct scalar *state) {
    struct scalar accepted = scalar(run, "plan-accepted"), verified;
    if (strlen(accepted.text) != 64 || strspn(accepted.text, "abcdef0123456789") != 64 || strcmp(state->text, "succeeded")) return unknown;
    verified = scalar(run, "verification-plan-sha256");
    return same(&accepted, &verified) ? scalar(run, "verified-at") : unknown;
}

static bool is_record(const char *directory, const char *name) {
    char path[F_PATH]; struct stat st;
    return !f_path(path, sizeof(path), directory, name) && !lstat(path, &st) && S_ISREG(st.st_mode);
}

static void sum(struct hydra_text *out, int64_t value) {
    if (value < 0) hydra_text_add(out, "\t-"); else hydra_text_format(out, "\t%lld", (long long)value);
}

static void run_row(struct hydra_text *out, const char *run, const char *id, bool complete) {
    struct scalar shown = scalar(run, "state"), name = scalar(run, "workflow-id"), project = scalar(run, "project-id"), created = scalar(run, "created-at");
    struct scalar state, recoveries, started, completed, verified = unknown, state_after, recoveries_after; struct wt_known known; bool plan;
    if (!strcmp(shown.text, "running") && !owner_fresh(run)) shown = (struct scalar){"stale"};
    state = scalar(run, "state"); recoveries = scalar(run, "recovery-count");
    started = scalar(run, "started-at"); completed = scalar(run, "completed-at");
    known = wt_metrics_known(run);
    plan = is_record(run, "compiled.json");
    if (plan) verified = verified_at(run, &state);
    /* The files are replaced one at a time. What was read while the run moved
     * on or was recovered does not belong together. */
    state_after = scalar(run, "state"); recoveries_after = scalar(run, "recovery-count");
    if (!same(&state, &state_after) || !same(&recoveries, &recoveries_after)) {
        started = completed = verified = recoveries = unknown;
        known = (struct wt_known){-1, -1, -1};
    }
    hydra_text_format(out, "R\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%d", id, name.text, shown.text, project.text, created.text,
        complete ? "complete" : "partial", started.text, completed.text, verified.text, recoveries.text, plan ? 1 : 0);
    sum(out, known.unknown_outcomes); sum(out, known.operator_actions); sum(out, known.transfer_bytes);
    hydra_text_add(out, "\n");
}

/* ---- the step rows ------------------------------------------------------- */

struct listed { char *names[MAX_RUN_STEPS]; bool used[MAX_RUN_STEPS]; size_t count; };

/* The position of the step a row is about, whose name ends at a tab. */
static size_t listed_step(const struct listed *steps, const char *name, size_t length) {
    size_t i;
    for (i = 0; i < steps->count && (strncmp(steps->names[i], name, length) || steps->names[i][length]); i++) { }
    return i;
}

static bool step_name(const char *name) {
    return *name >= 'a' && *name <= 'z' && name[strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_-")] == '\0';
}

static struct scalar attempt_end(const char *step, const char *attempts) {
    char attempt[F_PATH]; size_t digits = strspn(attempts, "0123456789");
    if (!digits || digits > 6 || attempts[digits] || f_format(attempt, sizeof(attempt), "%s/attempt-%s", step, attempts) || linked(attempt)) return unknown;
    return scalar(attempt, "completed-at");
}

static void step_row(struct hydra_text *out, const char *directory, const char *run, const char *step, const char *kind) {
    struct scalar attempts = scalar(directory, "attempts"), state = scalar(directory, "state"), started = scalar(directory, "started-at");
    struct scalar ended = attempt_end(directory, attempts.text), again = scalar(directory, "attempts");
    struct scalar ready = scalar(directory, "initial-ready-at"), first = scalar(directory, "initial-started-at");
    /* A new attempt began during this read: its times are not this one's. */
    if (!same(&attempts, &again)) attempts = started = ended = unknown;
    hydra_text_format(out, "S\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n", run, step, kind, state.text, attempts.text, started.text, ended.text, ready.text, first.text);
}

/* The next line of the graph without its NUL bytes; false at the end. An
 * unfinished last line is not a line. */
static bool graph_line(FILE *graph, char **line, size_t *room) {
    ssize_t count = getline(line, room, graph); size_t used = 0;
    if (count <= 0 || (*line)[count - 1] != '\n') return false;
    for (ssize_t i = 0; i < count - 1; i++) if ((*line)[i]) (*line)[used++] = (*line)[i];
    (*line)[used] = '\0'; return true;
}

/* One step line of the graph; false when the sample is full. */
static bool step_add(struct hydra_text *out, const char *run, const char *id, char **fields, struct listed *steps, size_t *seen, size_t *total) {
    const char *step = strtok_r(NULL, "\t", fields), *kind = step ? strtok_r(NULL, "\t", fields) : NULL; char directory[F_PATH];
    if (!step || !step_name(step)) { hydra_text_add(out, "X\tSkipped invalid step ID\n"); return true; }
    if (*seen >= MAX_RUN_STEPS || *total >= MAX_STEPS) { hydra_text_add(out, "X\tStep limit reached; partial sample\n"); return false; }
    ++*seen;
    if (f_format(directory, sizeof(directory), "%s/steps/%s", run, step) || linked(directory)) { hydra_text_add(out, "X\tSkipped symlinked step\n"); return true; }
    ++*total;
    if (!(steps->names[steps->count] = strdup(step))) { out->failed = true; return false; }
    steps->count++;
    step_row(out, directory, id, step, kind ? kind : "");
    return true;
}

/* The rows of the steps in graph order; false when the graph cannot be read. */
static bool graph_steps(struct hydra_text *out, const char *run, const char *id, struct listed *steps, size_t *total) {
    char *line = NULL, *fields; size_t room = 0, seen = 0; int fd = open_record(run, "graph.tsv"); FILE *graph = fd < 0 ? NULL : fdopen(fd, "r"); bool more = true;
    if (!graph) { if (fd >= 0) close(fd); return false; }
    while (more && graph_line(graph, &line, &room)) {
        const char *tag = strtok_r(line, "\t", &fields);
        if (tag && !strcmp(tag, "step")) more = step_add(out, run, id, &fields, steps, &seen, total);
    }
    free(line); fclose(graph); return true;
}

/* ---- the evidence rows --------------------------------------------------- */

/* The rows of rows that begin with tag and are about a listed step, under the
 * letter of the feed. Of a step's usage rows the first counts. */
static void evidence(struct hydra_text *out, const char *id, const char *rows, const char *tag, char letter, struct listed *steps) {
    size_t length = strlen(tag);
    for (const char *line = rows, *end; line && (end = strchr(line, '\n')); line = end + 1) {
        const char *name = line + length + 1; size_t step;
        if (strncmp(line, tag, length) || line[length] != '\t') continue;
        step = listed_step(steps, name, strcspn(name, "\t\n"));
        if (step == steps->count || (letter == 'U' && steps->used[step])) continue;
        if (letter == 'U') steps->used[step] = true;
        hydra_text_format(out, "%c\t%s\t%.*s\n", letter, id, (int)(end - name), name);
    }
}

static void evidence_rows(struct hydra_text *out, const char *run, const char *id, struct listed *steps) {
    struct hydra_text local = {0}, remote = {0}; char *here, *there;
    (void)wu_usage_rows(run, &local); wt_remote_rows(run, &remote);
    here = hydra_text_take(&local); there = hydra_text_take(&remote);
    if (!here || !there) out->failed = true;
    evidence(out, id, here, "usage", 'U', steps); evidence(out, id, there, "usage", 'U', steps);
    evidence(out, id, there, "remote", 'T', steps);
    free(here); free(there);
}

/* ---- the feed ------------------------------------------------------------ */

static void run_rows(struct hydra_text *out, const char *run, const char *id, size_t *total) {
    struct listed steps; char path[F_PATH]; bool complete = is_record(run, "graph.tsv");
    memset(&steps, 0, sizeof(steps));
    run_row(out, run, id, complete);
    if (!complete || f_path(path, sizeof(path), run, "steps") || linked(path) || !graph_steps(out, run, id, &steps, total)) {
        hydra_text_add(out, "X\tRecorded steps unavailable\n"); return;
    }
    evidence_rows(out, run, id, &steps);
    for (size_t i = 0; i < steps.count; i++) free(steps.names[i]);
}

/* One entry of the runs directory; false when no more are read. */
static bool entry_rows(struct hydra_text *out, const char *runs, const char *id, size_t *count, size_t *total) {
    char run[F_PATH]; struct stat st;
    if (f_path(run, sizeof(run), runs, id) || stat(run, &st) || !S_ISDIR(st.st_mode)) return true;
    if (linked(run)) { hydra_text_add(out, "X\tSkipped symlinked run\n"); return true; }
    if (!id[4] || strspn(id + 4, "0123456789abcdef") != strlen(id + 4)) { hydra_text_add(out, "X\tSkipped invalid run ID\n"); return true; }
    if (*count >= MAX_RUNS) { hydra_text_add(out, "X\tMore than 128 runs; partial sample in ID order\n"); return false; }
    ++*count; run_rows(out, run, id, total); return true;
}

static int name_order(const struct dirent **a, const struct dirent **b) { return strcmp((*a)->d_name, (*b)->d_name); }
static int is_run(const struct dirent *entry) { return !strncmp(entry->d_name, "run_", 4); }

/* Passes the sessions' rows through and counts the H rows among them. */
static size_t session_rows(void) {
    char *line = NULL; size_t room = 0, sessions = 0;
    while (getline(&line, &room, stdin) > 0) { fputs(line, stdout); if (!strncmp(line, "H\t", 2)) sessions++; }
    free(line); return sessions;
}

int ws_statistics_tsv(const char *runs) {
    struct dirent **entries = NULL; int found = scandir(runs, &entries, is_run, name_order), status = 0; size_t count = 0, total = 0, sessions; bool more = true;
    for (int i = 0; i < found; i++) {
        struct hydra_text rows = {0};
        if (more && !status) { more = entry_rows(&rows, runs, entries[i]->d_name, &count, &total); status = wu_print(&rows); }
        free(entries[i]);
    }
    free(entries);
    /* Without a Z row the reader knows that the feed is not whole. */
    if (status) return status;
    sessions = session_rows();
    printf("Z\t%zu\t%zu\t%zu\n", count, total, sessions);
    return ferror(stdout) ? 1 : 0;
}
