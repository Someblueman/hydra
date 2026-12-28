#include "fleet/sessions/sessions.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* The newest sessions that are shown; the control centre holds as many. */
#define ROWS_MOST 256U
#define HEADS_MOST 512U
#define SUMMARIES_MOST 4096U

/* started is 0 for a time nobody knows. */
struct row { char id[64]; int64_t started; char *text; };
struct rows { struct row *all; size_t count, room; struct hydra_text notes; bool failed; };

/* Takes over the text. */
static void row_add(struct rows *rows, const char *id, int64_t started, struct hydra_text *text) {
    struct row *grown;
    if (rows->count == rows->room) {
        if (!(grown = realloc(rows->all, (rows->room * 2 + 64) * sizeof(*grown)))) { rows->failed = true; hydra_text_free(text); return; }
        rows->all = grown; rows->room = rows->room * 2 + 64;
    }
    rows->all[rows->count] = (struct row){.started = started, .text = hydra_text_take(text)};
    if (!rows->all[rows->count].text || f_copy(rows->all[rows->count].id, sizeof(rows->all->id), id)) rows->failed = true;
    rows->count++;
}
static void rows_free(struct rows *rows) {
    for (size_t i = 0; i < rows->count; i++) free(rows->all[i].text);
    free(rows->all); hydra_text_free(&rows->notes);
}

/* --- heads --- */

/* Whether the times of one of its sessions are lost. */
static bool head_rows(struct rows *rows, struct session_head *head) {
    bool damaged = false;
    for (struct session *session = head->first; session; session = session->next) {
        struct hydra_text text = {0};
        if (session->summarised) continue;
        damaged = damaged || session->damaged;
        if (!session->counted || session->dropped) continue;
        if (!session->finished) session_advance(head->reading, session, head->reading->now);
        session_row(head, session, &text);
        row_add(rows, session->id, session->started == SESSION_UNKNOWN ? 0 : session->started, &text);
    }
    return damaged;
}
static void heads_rows(struct rows *rows, struct session_reading *reading, const char *directory) {
    struct f_names names; bool damaged = false; size_t read = 0;
    if (!f_names_load(&names, directory, "head_")) rows->failed = true;
    for (size_t i = 0; !rows->failed && i < names.count; i++) {
        struct session_head head;
        if (!f_valid_id(names.names[i], "head_")) continue;
        if (++read > HEADS_MOST) { hydra_text_format(&rows->notes, "X\tMore than %u heads; sessions are a partial sample\n", HEADS_MOST); break; }
        if (!session_head_load(&head, reading, names.names[i])) rows->failed = true;
        damaged = head_rows(rows, &head) || damaged;
        session_head_free(&head);
    }
    f_names_free(&names);
    if (reading->oversized) hydra_text_add(&rows->notes, "X\tSkipped an event log over 8 MiB; its sessions are partial\n");
    if (reading->full) hydra_text_format(&rows->notes, "X\tMore than %zu head sessions recorded; partial sample\n", reading->most);
    if (damaged) hydra_text_add(&rows->notes, "X\tA session checkpoint is missing or unreadable; its times are unknown\n");
}

/* --- summaries --- */

struct written { const char *id; time_t when; };
static int newest_written(const void *left, const void *right) {
    const struct written *a = left, *b = right;
    return a->when != b->when ? (a->when < b->when) - (a->when > b->when) : strcmp(a->id, b->id);
}
/* The summaries, the last written first. */
static struct written *summaries_find(const struct f_names *names, const char *directory, size_t *count) {
    struct written *found = calloc(names->count + 1, sizeof(*found));
    for (size_t i = 0; found && i < names->count; i++) {
        char path[F_PATH]; struct stat info;
        if (!f_valid_id(names->names[i], "instance_") || f_path(path, sizeof(path), directory, names->names[i]) || lstat(path, &info) || !S_ISREG(info.st_mode)) continue;
        found[(*count)++] = (struct written){names->names[i], info.st_mtime};
    }
    if (*count) qsort(found, *count, sizeof(*found), newest_written);
    return found;
}
/* Read after the heads: a session that is summarised meanwhile then is in both,
 * and none is in neither. */
static void summaries_rows(struct rows *rows, struct session_reading *reading) {
    char directory[F_PATH]; struct f_names names = {0}; struct written *found; size_t count = 0; bool damaged = false;
    if (f_path(directory, sizeof(directory), reading->project, "sessions")) return;
    if (session_link(directory)) { hydra_text_add(&rows->notes, "X\tSkipped symlinked session summaries\n"); return; }
    if (!f_names_load(&names, directory, "instance_") || !(found = summaries_find(&names, directory, &count))) { f_names_free(&names); rows->failed = true; return; }
    for (size_t i = 0; i < count && i < SUMMARIES_MOST; i++) {
        struct hydra_text text = {0}; int64_t started = session_summary_row(reading, found[i].id, &text);
        if (started == SESSION_UNKNOWN) { damaged = true; hydra_text_free(&text); }
        else row_add(rows, found[i].id, started, &text);
    }
    if (count > SUMMARIES_MOST) hydra_text_format(&rows->notes, "X\tMore than %u finished sessions summarised; reading the most recent\n", SUMMARIES_MOST);
    if (damaged) hydra_text_add(&rows->notes, "X\tSkipped an unreadable session summary\n");
    free(found); f_names_free(&names);
}

/* --- all of them --- */

static int newest_started(const void *left, const void *right) {
    const struct row *a = left, *b = right;
    return a->started != b->started ? (a->started < b->started) - (a->started > b->started) : strcmp(b->id, a->id);
}
/* Puts them in order and leaves out what is there twice. */
static void rows_order(struct rows *rows) {
    size_t kept = 0;
    if (rows->count) qsort(rows->all, rows->count, sizeof(*rows->all), newest_started);
    for (size_t i = 0; i < rows->count; i++) {
        if (kept && !strcmp(rows->all[kept - 1].id, rows->all[i].id)) free(rows->all[i].text);
        else rows->all[kept++] = rows->all[i];
    }
    rows->count = kept;
}
static char *rows_text(struct rows *rows, const struct session_reading *reading, size_t *sessions) {
    const char *ids[ROWS_MOST]; struct hydra_text *text = &rows->notes;
    rows_order(rows);
    if (rows->count > ROWS_MOST) hydra_text_format(text, "X\tMore than %u head sessions; showing the newest\n", ROWS_MOST);
    for (*sessions = 0; *sessions < rows->count && *sessions < ROWS_MOST; ++*sessions) {
        ids[*sessions] = rows->all[*sessions].id;
        hydra_text_add(text, rows->all[*sessions].text);
    }
    session_usage_rows(reading->project, ids, *sessions, reading->now, text);
    return hydra_text_take(text);
}
char *session_rows(const char *project, int64_t now, size_t *sessions) {
    struct session_reading reading; struct rows rows = {0}; char directory[F_PATH], heads[F_PATH], *text = NULL;
    *sessions = 0;
    if (f_format(directory, sizeof(directory), "%s/projects/%s", f_state_root(), project) || f_path(heads, sizeof(heads), directory, "heads") || f_present(heads) != F_FOUND) return strdup("");
    if (session_link(directory) || session_link(heads)) return strdup("X\tSkipped symlinked head state\n");
    if (!session_reading_open(&reading, directory, now)) hydra_text_add(&rows.notes, "X\tSkipped symlinked activity coverage\n");
    if (reading.coverage_damaged) hydra_text_add(&rows.notes, "X\tActivity coverage unreadable; observed time unknown\n");
    heads_rows(&rows, &reading, heads);
    summaries_rows(&rows, &reading);
    if (!rows.failed) text = rows_text(&rows, &reading, sessions);
    rows_free(&rows); session_reading_close(&reading);
    return text;
}
