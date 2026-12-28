#define _XOPEN_SOURCE 700
#include "fleet/head/spawn.h"
#include "fleet/head/head.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* The small part of YAML that a config.yml may use:
 *
 *   windows:
 *     - name: editor
 *       dir: src
 *       layout: main-vertical
 *       env:
 *         KEY: value
 *       panes:
 *         - nvim
 *         - cmd: make watch
 *           split: v
 *           dir: build
 *           env:
 *             KEY: value
 *   startup:
 *     - git status
 */

/* --- reading --- */

enum section { NO_SECTION, IN_WINDOWS, IN_STARTUP };
struct reader { struct windows *into; enum section section; bool in_panes, in_settings; };
struct line { const char *text; size_t length, indent; };

static struct window *last_window(const struct windows *w) { return w->count ? &w->all[w->count - 1] : NULL; }
static struct pane *last_pane(const struct windows *w) { struct window *window = last_window(w); return window && window->count ? &window->panes[window->count - 1] : NULL; }
static void keep(struct windows *w, char **where, const char *value, size_t length) {
    free(*where);
    if (!(*where = strndup(value, length))) w->failed = true;
}
/* What comes after key when the line starts with it. */
static bool field(const struct line *line, const char *key, struct line *value) {
    size_t length = strlen(key);
    if (line->length < length || strncmp(line->text, key, length)) return false;
    *value = (struct line){line->text + length, line->length - length, line->indent};
    while (value->length && isspace((unsigned char)*value->text)) { value->text++; value->length--; }
    return true;
}
static void add_window(struct reader *r, const struct line *name) {
    struct windows *w = r->into; struct window *grown = realloc(w->all, (w->count + 1) * sizeof(*grown));
    if (!grown) { w->failed = true; return; }
    w->all = grown; grown[w->count++] = (struct window){0};
    keep(w, &grown[w->count - 1].name, name->text, name->length);
    r->in_panes = r->in_settings = false;
}
static void add_pane(struct reader *r, const struct line *item) {
    struct window *window = last_window(r->into); struct pane *grown = realloc(window->panes, (window->count + 1) * sizeof(*grown)); struct line command = *item;
    (void)field(item, "cmd:", &command);
    if (!grown) { r->into->failed = true; return; }
    window->panes = grown; grown[window->count++] = (struct pane){0};
    keep(r->into, &grown[window->count - 1].command, command.text, command.length);
    r->in_settings = false;
}
/* "KEY: value" as KEY=value. */
static void add_setting(struct words *settings, const struct line *line) {
    const char *colon = memchr(line->text, ':', line->length); struct hydra_text text = {0}; char *pair; const char *value;
    if (!colon) return;
    for (value = colon + 1; value < line->text + line->length && isspace((unsigned char)*value);) value++;
    hydra_text_format(&text, "%.*s=%.*s", (int)(colon - line->text), line->text, (int)(line->text + line->length - value), value);
    if ((pair = hydra_text_take(&text))) words_add(settings, pair, strlen(pair)); else settings->failed = true;
    free(pair);
}
static void read_attribute(struct reader *r, const struct line *line, struct words *settings, char **directory, char **other, const char *other_key, size_t indent) {
    struct line value;
    if (line->indent < indent) return;
    if (r->in_settings && line->indent >= indent + 2) add_setting(settings, line);
    else if (field(line, "dir:", &value)) keep(r->into, directory, value.text, value.length);
    else if (field(line, other_key, &value)) keep(r->into, other, value.text, value.length);
    else if (field(line, "env:", &value)) r->in_settings = true;
}
static void read_window_line(struct reader *r, const struct line *line) {
    struct window *window = last_window(r->into); struct pane *pane = last_pane(r->into); struct line value;
    if (line->indent >= 2 && field(line, "- name:", &value)) add_window(r, &value);
    else if (!window) return;
    else if (line->indent >= 4 && field(line, "panes:", &value)) { r->in_panes = true; r->in_settings = false; }
    else if (!r->in_panes) read_attribute(r, line, &window->settings, &window->directory, &window->layout, "layout:", 4);
    else if (line->indent >= 6 && field(line, "-", &value)) add_pane(r, &value);
    else if (pane) read_attribute(r, line, &pane->settings, &pane->directory, &pane->split, "split:", 8);
}
static void read_line(struct reader *r, const struct line *line) {
    struct line value;
    if (!line->length || *line->text == '#') return;
    if (!line->indent && *line->text != '-') {
        r->section = field(line, "windows:", &value) ? IN_WINDOWS : field(line, "startup:", &value) ? IN_STARTUP : NO_SECTION;
        r->in_panes = r->in_settings = false;
    } else if (r->section == IN_WINDOWS) read_window_line(r, line);
    else if (r->section == IN_STARTUP && line->indent >= 2 && field(line, "-", &value)) words_add(&r->into->startup, value.text, value.length);
}
void windows_parse(struct windows *windows, const char *text) {
    struct reader r = {.into = windows};
    *windows = (struct windows){0};
    while (*text) {
        size_t length = strcspn(text, "\n"), indent = strspn(text, " "); struct line line = {text, length, indent};
        while (line.length && isspace((unsigned char)*line.text)) { line.text++; line.length--; }
        while (line.length && isspace((unsigned char)line.text[line.length - 1])) line.length--;
        read_line(&r, &line);
        text += length; if (*text) text++;
    }
}
static void free_window(struct window *window) {
    for (size_t i = 0; i < window->count; i++) { free(window->panes[i].command); free(window->panes[i].split); free(window->panes[i].directory); words_free(&window->panes[i].settings); }
    free(window->panes); free(window->name); free(window->directory); free(window->layout); words_free(&window->settings);
}
void windows_free(struct windows *windows) {
    for (size_t i = 0; i < windows->count; i++) free_window(&windows->all[i]);
    free(windows->all); words_free(&windows->startup);
    *windows = (struct windows){0};
}

/* --- opening --- */

static bool filled(const char *text) { return text && *text; }
/* A directory of the configuration is in the worktree unless it is absolute. */
static bool place(const char *directory, const char *tree, char path[F_PATH]) {
    if (!filled(directory)) return !f_copy(path, F_PATH, tree);
    return *directory == '/' ? !f_copy(path, F_PATH, directory) : !f_path(path, F_PATH, tree, directory);
}
/* The session's own window goes, and the first of the configuration is 0. */
static void replace_own(const char *session, const char *window) {
    char first[F_TMUX_TARGET];
    if (!terminal_target(session, "0", first)) return;
    (void)terminal_do((const char *const[]){"kill-window", "-a", "-t", window, NULL});
    (void)terminal_do((const char *const[]){"move-window", "-s", window, "-t", first, NULL});
}
static char *open_window(const struct start *start, const struct window *window, size_t number, const char *directory) {
    char target[F_TMUX_TARGET], usual[32]; const char *name = window->name;
    if (!filled(name)) { if (f_format(usual, sizeof(usual), "win%zu", number)) return NULL; name = usual; }
    return f_session_target(start->session, target) ? terminal_ask((const char *const[]){"new-window", "-P", "-F", "#{window_id}", "-t", target, "-n", name, "-c", directory, NULL}) : NULL;
}
/* For the windows and panes that follow. */
static void share_settings(const struct words *settings, const char *session) {
    char target[F_TMUX_TARGET];
    if (!f_session_target(session, target)) return;
    for (size_t i = 0; i < settings->count; i++) {
        char *value = strchr(settings->at[i], '=');
        if (!value || value == settings->at[i]) continue;
        *value = '\0'; (void)terminal_do((const char *const[]){"set-environment", "-t", target, settings->at[i], value + 1, NULL}); *value = '=';
    }
}
static void add_exports(struct hydra_text *line, const struct words *settings) {
    for (size_t i = 0; i < settings->count; i++) hydra_text_format(line, "%sexport %s", line->length ? "; " : "", settings->at[i]);
}
/* A pane has the settings of its window and of the windows before it. */
static char *pane_settings(const struct windows *windows, size_t window, const struct pane *pane, const char *directory) {
    struct hydra_text line = {0}; char *quoted = directory ? f_quote(directory) : NULL;
    if (quoted) hydra_text_format(&line, "cd %s", quoted);
    for (size_t i = 0; i <= window; i++) add_exports(&line, &windows->all[i].settings);
    add_exports(&line, &pane->settings);
    free(quoted);
    return hydra_text_take(&line);
}
static void open_pane(const struct windows *windows, size_t at, const struct pane *pane, bool first, const char *window, const char *tree) {
    const struct window *in = &windows->all[at]; char directory[F_PATH], *settings; bool vertical = filled(pane->split) && !strcmp(pane->split, "v");
    if (!filled(pane->command) || !place(filled(pane->directory) ? pane->directory : in->directory, tree, directory)) return;
    (void)terminal_do((const char *const[]){"select-window", "-t", window, NULL});
    if (!first) (void)terminal_do((const char *const[]){"split-window", vertical ? "-v" : "-h", "-t", window, "-c", directory, NULL});
    /* The first pane came with the window, so it is in the window's directory. */
    settings = pane_settings(windows, at, pane, first && filled(pane->directory) ? directory : NULL);
    if (filled(settings)) (void)terminal_type(window, settings);
    free(settings);
    (void)terminal_type(window, pane->command);
    (void)terminal_do((const char *const[]){"select-layout", "-t", window, "tiled", NULL});
    if (filled(in->layout)) (void)terminal_do((const char *const[]){"select-layout", "-t", window, in->layout, NULL});
}
static void open_one(const struct windows *windows, size_t at, const struct start *start) {
    const struct window *window = &windows->all[at]; char directory[F_PATH], *id; bool first = true;
    if (!place(window->directory, start->tree, directory) || !(id = open_window(start, window, at, directory))) return;
    if (!at && !start->profile.agent) replace_own(start->session, id);
    share_settings(&window->settings, start->session);
    if (filled(window->layout)) (void)terminal_do((const char *const[]){"set-window-option", "-t", id, "@hydra_layout", window->layout, NULL});
    for (size_t i = 0; i < window->count; i++) { open_pane(windows, at, &window->panes[i], first, id, start->tree); first = false; }
    free(id);
}
void windows_open(const struct windows *windows, const struct start *start) {
    char main_window[F_TMUX_TARGET], *pane;
    if (!terminal_target(start->session, "0", main_window)) return;
    for (size_t i = 0; i < windows->count; i++) open_one(windows, i, start);
    /* By its ID: the user's tmux can count the panes of a new window from 1. */
    pane = windows->startup.count ? terminal_ask((const char *const[]){"list-panes", "-t", main_window, "-F", "#{pane_id}", NULL}) : NULL;
    for (size_t i = 0; pane && i < windows->startup.count; i++) (void)terminal_type(pane, windows->startup.at[i]);
    free(pane);
    if (start->profile.agent) (void)terminal_do((const char *const[]){"select-window", "-t", main_window, NULL});
}

/* --- built-in layouts --- */

/* tmux 3.4 fails -p in a session that nobody has attached to; tmux 3.0 does
 * not know a percentage for -l. */
static void split(const char *pane, const char *direction, const char *directory) {
    if (!terminal_do((const char *const[]){"split-window", "-l", "30%", "-t", pane, direction, "-c", directory, NULL}))
        (void)terminal_do((const char *const[]){"split-window", "-p", "30", "-t", pane, direction, "-c", directory, NULL});
}
void windows_layout(const char *layout, const struct start *start) {
    char left[F_TMUX_TARGET], right[F_TMUX_TARGET]; bool full = !strcmp(layout, "full");
    if (hook_run("layout", &(struct hook_about){start->tree, start->repository, start->session, start->branch, start->head.project, start->head.id, start->instance})) return;
    if ((!full && strcmp(layout, "dev")) || !terminal_target(start->session, "0.0", left) || !terminal_target(start->session, "0.1", right)) return;
    split(left, "-h", start->tree);
    if (full) split(right, "-v", start->tree);
    (void)terminal_do((const char *const[]){"select-pane", "-t", left, NULL});
}
