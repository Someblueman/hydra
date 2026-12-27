#include "fleet/list/list.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <stdlib.h>
#include <string.h>

static char *field_or_dash(const struct f_head *head, const char *name) {
    char *value = f_head_field(head, name);
    if (value && *value) return value;
    free(value);
    return strdup("-");
}
/* An age in its two largest units; "-" for a time that is still to come. */
static char *duration_text(long long age) {
    struct hydra_text text = {0}; long long days, hours, minutes;
    minutes = age / 60; hours = age / 3600; days = age / 86400;
    if (age < 0) hydra_text_add(&text, "-");
    else if (age < 60) hydra_text_format(&text, "%llds", age);
    else if (age < 3600) hydra_text_format(&text, "%lldm", minutes);
    else if (age < 86400) hydra_text_format(&text, "%lldh %lldm", hours, minutes % 60);
    else hydra_text_format(&text, "%lldd %lldh", days, hours % 24);
    return hydra_text_take(&text);
}
static bool set_age(struct list_row *row, time_t now) {
    if (*row->created && strspn(row->created, "0123456789") == strlen(row->created)) row->age = (long long)now - strtoll(row->created, NULL, 10);
    row->duration = strcmp(row->created, "-") ? duration_text(row->age) : strdup("");
    return row->duration != NULL;
}
static bool row_read(struct list_row *row, const struct f_head_row *record) {
    const struct f_head *head = &record->head;
    row->branch = record->branch;
    row->session = field_or_dash(head, "session"); row->profile = field_or_dash(head, "profile");
    row->group = field_or_dash(head, "group"); row->created = field_or_dash(head, "created-at");
    row->dependencies = field_or_dash(head, "dependencies"); row->pull = field_or_dash(head, "pr");
    return row->session && row->profile && row->group && row->created && row->dependencies && row->pull;
}
/* A branch stands for the first record that carries it, as for every command
 * that takes one, also when a later record of it is listed. */
static bool row_observe(struct list_row *row, const struct list_heads *list, time_t now) {
    const struct f_head *head = f_heads_find(&list->heads, row->branch); char *mode = head ? f_head_field(head, "terminal-mode") : NULL;
    row->headless = mode && !strcmp(mode, "headless");
    free(mode);
    row->active = row->headless || f_sessions_has(&list->sessions, row->session);
    row->current = list->sessions.current && !strcmp(list->sessions.current, row->session);
    return set_age(row, now) && f_lifecycle_load(&row->state, head, &list->sessions);
}
static void row_free(struct list_row *row) {
    free(row->session); free(row->profile); free(row->group); free(row->created); free(row->dependencies); free(row->pull);
    free(row->duration); free(row->pull_state); free(row->base_ref); f_lifecycle_free(&row->state);
    *row = (struct list_row){0};
}
static bool any_terminal(const struct list_heads *list) {
    for (size_t i = 0; i < list->count; i++) if (strcmp(list->rows[i].session, "-")) return true;
    return false;
}
bool list_load(struct list_heads *list, const char *group) {
    time_t now = time(NULL);
    *list = (struct list_heads){0};
    if (!f_heads_load(&list->heads)) return true;
    if (!(list->rows = calloc(list->heads.count + 1U, sizeof(*list->rows)))) return false;
    for (size_t i = 0; i < list->heads.count; i++) {
        struct list_row *row = &list->rows[list->count];
        if (!f_head_listed(&list->heads.rows[i])) continue;
        list->count++; list->any = true;
        if (!row_read(row, &list->heads.rows[i])) return false;
        if (group && strcmp(group, row->group)) { row_free(row); list->count--; }
    }
    if (any_terminal(list)) f_sessions_load(&list->sessions, list->heads.project);
    for (size_t i = 0; i < list->count; i++) if (!row_observe(&list->rows[i], list, now)) return false;
    return true;
}
void list_free(struct list_heads *list) {
    for (size_t i = 0; i < list->count; i++) row_free(&list->rows[i]);
    free(list->rows); f_sessions_free(&list->sessions); f_heads_free(&list->heads);
    *list = (struct list_heads){0};
}
