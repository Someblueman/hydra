#include "settings.h"
#include "pane.h"
#include "settings_page.h"
/* The Settings screen's drawing: the list under its headings, and beside it
 * (from 90 columns; beneath it on a narrower screen, where there is room)
 * what the selected setting does, what it applies to and how it was set. */

#define SIDE_BY_SIDE 90
#define NAME_WIDTH 26
#define BENEATH 8            /* rows of the detail under the list */

static const char *group_name(const struct settings_model *m, enum setting_group group, char *out, size_t size) {
    static const char *const names[] = {"Agents", "Runs on this computer", "Control centre", "Your phone", "", "Notifications", "Plans"};
    const char *project = m->project_name;
    if (group < GROUP_PROJECT) copy_text(out, size, names[group]);
    else if (group == GROUP_PROJECT) text_set(out, size, "Agents in %.80s", project);
    else text_set(out, size, "%s in %.80s", names[group], project);
    return out;
}

/* A heading before the first setting of each group, and a blank row before
 * the headings where all of it fits. */
#define HEADING(group) (SETTINGS + (int)(group))
#define BLANK (HEADING(GROUP_PLANS) + 1)
static size_t display_rows(const enum setting_id *rows, size_t count, int out[2 * SETTINGS], int room) {
    size_t i, n = 0;
    bool apart;
    for (i = 1; i < count; i++) n += settings_table[rows[i - 1]].group != settings_table[rows[i]].group;
    apart = (int)(count + 2U * n + 1U) <= room;
    n = 0;
    for (i = 0; i < count; i++) {
        enum setting_group group = settings_table[rows[i]].group;
        if (i && apart && settings_table[rows[i - 1]].group != group) out[n++] = BLANK;
        if (!i || settings_table[rows[i - 1]].group != group) out[n++] = HEADING(group);
        out[n++] = (int)rows[i];
    }
    return n;
}

/* Keeps the selection in view, with its heading when that is just above. */
static size_t list_top(struct native_settings *s, const int *shown, size_t n, int selected, int room) {
    size_t at = 0;
    while (at < n && shown[at] != selected) at++;
    if (at >= s->top + (size_t)room) s->top = at - (size_t)room + 1U;
    if (at && shown[at - 1] >= SETTINGS && room > 1) at--;
    if (s->top > at) s->top = at;
    if (n <= (size_t)room) s->top = 0;
    else if (s->top > n - (size_t)room) s->top = n - (size_t)room;
    return s->top;
}

static struct kt_style value_tone(const struct settings_model *m, enum setting_id id) {
    return settings_untouched(m, id) ? KT_MUTED : KT_STYLE(KT_COLOR_ACCENT, KT_COLOR_SURFACE, 0);
}

static void draw_setting(struct app *app, const struct pane *p, int y, enum setting_id id, bool selected) {
    const struct settings_model *m = &app->settings->model;
    char value[2048];
    int name = p->width - 4 < NAME_WIDTH * 2 ? (p->width - 4) / 2 : NAME_WIDTH;
    settings_value(m, id, value, sizeof(value));
    kt_text_aligned(&app->frame, (struct kt_rect){p->x + 3, y, name, 1}, settings_table[id].name, KT_ALIGN_LEFT,
                    selected ? KT_STYLE(KT_COLOR_ON_SELECTION, KT_COLOR_SURFACE, KT_BOLD) : KT_BASE);
    kt_text_aligned(&app->frame, (struct kt_rect){p->x + 4 + name, y, p->width - 5 - name, 1}, value, KT_ALIGN_LEFT, value_tone(m, id));
    if (selected) selection_mark(app, (struct kt_rect){p->x, y, p->width, 1}, true);
    record_hit(app, (struct kt_rect){p->x, y, p->width, 1}, (size_t)id);
}

static void draw_list(struct app *app, const struct pane *p) {
    struct native_settings *s = app->settings;
    enum setting_id rows[SETTINGS], selected = settings_selected(s);
    int shown[2 * SETTINGS], y = p->body, room = p->bottom - p->body;
    size_t count = settings_rows(&s->model, rows), n = display_rows(rows, count, shown, room), i;
    char text[160];
    pane_rule_styled(&app->frame, (struct kt_rect){p->x, p->y, p->width + 1, 1}, "Settings", true);
    if (room < 1) return;
    s->page_rows = room;
    for (i = list_top(s, shown, n, (int)selected, room); i < n && y < p->bottom; i++, y++) {
        if (shown[i] < SETTINGS) draw_setting(app, p, y, (enum setting_id)shown[i], shown[i] == (int)selected);
        else if (shown[i] != BLANK)
            kt_text_aligned(&app->frame, (struct kt_rect){p->x + 1, y, p->width - 2, 1},
                            group_name(&s->model, (enum setting_group)(shown[i] - SETTINGS), text, sizeof(text)), KT_ALIGN_LEFT,
                            KT_STYLE(KT_COLOR_MUTED, KT_COLOR_SURFACE, KT_BOLD));
    }
}

/* ---- the selected setting ---------------------------------------------------- */

static void scope_text(const struct settings_model *m, enum setting_id id, char *out, size_t size) {
    enum setting_group group = settings_table[id].group;
    if (group == GROUP_AGENTS) copy_text(out, size, "For every project on this computer.");
    else if (group == GROUP_LIMITS) copy_text(out, size, "For everything Hydra runs on this computer.");
    else if (group == GROUP_SCREEN) copy_text(out, size, "For the control centre, at once and the next time it opens.");
    else if (group == GROUP_PHONE) copy_text(out, size, "For the agents of every project on this computer.");
    else if (m->registered) text_set(out, size, "For %s only.", m->project_name);
    else text_set(out, size, "For %s only. Hydra has not worked in this project yet; the first change here registers it.", m->project_name);
}

static void warnings(struct app *app, enum setting_id id) {
    const char *variable = settings_override(id);
    char text[200];
    if (!variable) return;
    text_set(text, sizeof(text), "%s is set to %.60s where Hydra was started and decides each time Hydra opens.", variable, getenv(variable));
    paragraph(app, text, KT_WARNING);
}

static void gap(struct app *app, bool roomy) { if (roomy) app->line++; }

static void draw_detail(struct app *app, const struct pane *p, bool roomy) {
    const struct settings_model *m = &app->settings->model;
    enum setting_id id = settings_selected(app->settings);
    const struct setting *setting = &settings_table[id];
    char value[2048], text[256];
    pane_rule_styled(&app->frame, (struct kt_rect){p->x, p->y, p->width + 1, 1}, setting->name, false);
    pane_content(app, p);
    settings_value(m, id, value, sizeof(value));
    gap(app, roomy);
    paragraph(app, value, settings_untouched(m, id) ? KT_STRONG : value_tone(m, id));
    if (roomy) paragraph(app, settings_untouched(m, id) ? "The default." : "Changed from the default.", KT_FAINT);
    gap(app, roomy);
    paragraph(app, setting->help, KT_BASE);
    gap(app, roomy);
    scope_text(m, id, text, sizeof(text));
    paragraph(app, text, KT_MUTED);
    warnings(app, id);
    if (!roomy) return;
    app->line++;
    choice_row(app, KEY_SETTINGS_CHANGE, setting->kind == SET_SWITCH ? "turn it on or off" : "change it", 6);
    app->line++;
    text_set(text, sizeof(text), "In a terminal: %s", setting->command);
    paragraph(app, text, KT_FAINT);
}

/* ---- the screen -------------------------------------------------------------- */

static void notice(struct app *app, const char *text, struct kt_style tone) {
    struct pane p = {1, 2, app->cols - 3, app->rows - 2, 3, true};
    pane_rule_styled(&app->frame, (struct kt_rect){p.x, p.y, p.width + 1, 1}, "Settings", true);
    pane_content(app, &p);
    app->content_x = 2; app->content_width = app->cols - 5;
    paragraph(app, text, tone);
}

void settings_render(struct app *app) {
    struct pane list = {1, 2, app->cols - 3, app->rows - 2, 3, true}, detail = list;
    if (!app->settings || !app->settings->read) {
        bool failed = app->settings && app->settings->failed;
        notice(app, failed ? "The settings could not be read. Ctrl-R tries again; hydra doctor says what is wrong." : "Reading the settings...", failed ? KT_WARNING : KT_MUTED);
        return;
    }
    if (app->cols >= SIDE_BY_SIDE) {
        list.width = app->cols >= 130 ? 70 : app->cols * 11 / 20;
        detail.x = list.width + 4; detail.width = app->cols - list.width - 6;
        draw_list(app, &list);
        pane_sink(app, &list);
        draw_detail(app, &detail, app->rows >= 20);
        return;
    }
    if (app->rows >= 20) { list.bottom -= BENEATH; detail.y = list.bottom; detail.body = detail.y + 1; }
    draw_list(app, &list);
    if (app->rows >= 20) draw_detail(app, &detail, false);
}
