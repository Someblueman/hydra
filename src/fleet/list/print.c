#include "fleet/list/list.h"
#include "fleet/support/answer.h"
#include "fleet/support/json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put_or_null(const char *value) { f_print_json_or_null(strcmp(value, "-") ? value : ""); }
void list_print_identity(const struct list_row *row) {
    fputs("{\"branch\": ", stdout); f_print_json(row->branch);
    fputs(", \"session\": ", stdout); f_print_json(row->session);
    printf(", \"terminal_mode\": \"%s\", \"ai\": ", row->headless ? "headless" : "interactive"); put_or_null(row->profile);
}
void list_print_waiting(const struct f_lifecycle *state) {
    const struct f_waiting *waiting = &state->waiting; struct hydra_text id = {0}; char *text;
    if (!*waiting->kind) { fputs("null", stdout); return; }
    hydra_text_format(&id, "%s:%s:%s", state->instance, waiting->since, waiting->key);
    text = hydra_text_take(&id);
    printf("{\"kind\":\"%s\",\"since\":%s,\"detail\":", waiting->kind, waiting->since); f_print_json_or_null(waiting->detail);
    fputs(",\"id\":", stdout); f_print_json(text ? text : ""); printf(",\"reply\":\"%s\"}", waiting->reply);
    free(text);
}
void list_print_state(const struct list_row *row) {
    const struct f_lifecycle *state = &row->state;
    fputs(", \"instance_id\": ", stdout); f_print_json_or_null(state->instance);
    fputs(", \"declared_outcome\": ", stdout); f_print_json_or_null(state->outcome);
    fputs(", \"observed_status\": ", stdout); f_print_json(state->observed);
    fputs(", \"observed_confidence\": ", stdout); f_print_json(state->confidence);
    printf(", \"liveness\": \"%s\", \"waiting\": ", state->liveness); list_print_waiting(state);
    printf(", \"complete\": %s", state->complete ? "true" : "false");
}
void list_print_age_and_agent(const struct list_row *row) {
    if (*row->duration) printf("(%s)", row->duration);
    if (strcmp(row->profile, "-")) printf("%s[ai: %s]", *row->duration ? " " : "", row->profile);
}
void list_print_lifecycle(const struct list_row *row) {
    const struct f_lifecycle *state = &row->state;
    printf("[declared: %s] [observed: %s/%s] [live: %s]", *state->outcome ? state->outcome : "none", state->observed, state->confidence, state->liveness);
    if (*state->waiting.kind) printf(" [waiting: %s]", state->waiting.kind);
}

/* The state in plain words. */
static const char *state_word(const struct list_row *row) {
    static const char *const words[][2] = {{"starting", "running"}, {"running", "running"}, {"idle", "idle"}, {"exited", "stopped"}, {"failed", "stopped"}};
    if (!row->active) return "terminal gone";
    if (*row->state.waiting.kind) return strcmp(row->state.waiting.kind, "turn") ? "needs you" : "your turn";
    if (!strcmp(row->state.liveness, "live")) return "running";
    if (!strcmp(row->state.liveness, "stopped")) return "stopped";
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) if (!strcmp(row->state.observed, words[i][0])) return words[i][1];
    return "unknown";
}
/* Characters, not bytes: a branch may have a name in any script. */
static size_t width(const char *text) {
    size_t count = 0;
    for (; *text; text++) if (((unsigned char)*text & 0xc0U) != 0x80U) count++;
    return count;
}
#define COLUMNS 6
static void cells_of(const struct list_row *row, const char *cells[COLUMNS], char *git, size_t size) {
    cells[0] = row->branch; cells[1] = row->profile; cells[2] = state_word(row);
    cells[3] = *row->state.outcome ? row->state.outcome : "-"; cells[4] = *row->duration ? row->duration : "-";
    cells[5] = row->base_ref && !f_format(git, size, "+%lld/-%lld dirty=%lld", row->ahead, row->behind, row->dirty) ? git : "unavailable";
}
static void print_line(char mark, const char *const cells[COLUMNS], const size_t widths[COLUMNS], size_t columns) {
    printf("%c ", mark);
    for (size_t i = 0; i < columns; i++) {
        fputs(cells[i], stdout);
        for (size_t at = width(cells[i]); i + 1 < columns && at < widths[i] + 2; at++) putchar(' ');
    }
    putchar('\n');
}
void list_print_table(const struct list_heads *list, bool git) {
    static const char *const names[COLUMNS] = {"BRANCH", "AGENT", "SESSION", "REPORTED", "AGE", "GIT"};
    const char *cells[COLUMNS]; char counts[96]; size_t widths[COLUMNS], columns = git ? COLUMNS : COLUMNS - 1;
    if (!list->count) { puts("  (no heads match)"); return; }
    for (size_t i = 0; i < COLUMNS; i++) widths[i] = strlen(names[i]);
    for (size_t row = 0; row < list->count; row++) {
        cells_of(&list->rows[row], cells, counts, sizeof(counts));
        for (size_t i = 0; i < COLUMNS; i++) if (width(cells[i]) > widths[i]) widths[i] = width(cells[i]);
    }
    print_line(' ', names, widths, columns);
    for (size_t row = 0; row < list->count; row++) {
        cells_of(&list->rows[row], cells, counts, sizeof(counts));
        print_line(list->rows[row].current ? '*' : ' ', cells, widths, columns);
    }
}
