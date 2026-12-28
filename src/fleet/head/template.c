#define _XOPEN_SOURCE 700
#include "fleet/head/spawn.h"
#include "fleet/state/records.h"
#include "fleet/state/trust.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>

#define TEMPLATE_LIMIT (1024U * 1024U)
static const char *const endings[] = {".yml", ".yaml"};

static bool find(const char *name, char path[F_PATH]) {
    char directory[F_PATH], file[256];
    if (strchr(name, '/') || f_path(directory, sizeof(directory), f_home, "templates")) return false;
    for (size_t i = 0; i < 2; i++) if (!f_format(file, sizeof(file), "%s%s", name, endings[i]) && f_record_file(directory, file)) return !f_path(path, F_PATH, directory, file);
    return false;
}
static void say_known(void) {
    char directory[F_PATH]; struct f_names names = {0}; bool any = false;
    if (!f_path(directory, sizeof(directory), f_home, "templates") && f_names_load(&names, directory, ""))
        for (size_t i = 0; i < names.count; i++) {
            char *dot = strrchr(names.names[i], '.');
            if (!dot || !f_record_file(directory, names.names[i]) || (strcmp(dot, endings[0]) && strcmp(dot, endings[1]))) continue;
            fprintf(stderr, "%s%.*s", any ? " " : "Available templates: ", (int)(dot - names.names[i]), names.names[i]);
            any = true;
        }
    fputs(any ? "\n" : "No templates available. Create one with: hydra template create <name>\n", stderr);
    f_names_free(&names);
}
bool template_find(const char *name, char path[F_PATH]) {
    if (find(name, path)) return true;
    fprintf(stderr, "Error: Template '%s' not found\n", name);
    say_known();
    return false;
}
char *template_field(const char *path, const char *field) {
    char *text = f_read(path, TEMPLATE_LIMIT), *found = NULL; size_t length = strlen(field);
    for (char *line = text; line && *line && !found; line += strcspn(line, "\n"), line += *line == '\n') {
        char *value = line + length + 1; size_t size;
        if (strncmp(line, field, length) || line[length] != ':') continue;
        value += strspn(value, " \t"); size = strcspn(value, "\r\n");
        while (size && strchr(" \t", value[size - 1])) size--;
        if (size && strchr("\"'", *value)) { value++; size--; }
        if (size && strchr("\"'", value[size - 1])) size--;
        found = strndup(value, size);
    }
    free(text);
    return found;
}

/* --- filling it in --- */

static const char *variable(const struct start *start, const char *name, size_t length) {
    const struct { const char *name, *value; } known[] = {
        {"BRANCH", start->branch}, {"SESSION", start->session}, {"WORKTREE", start->tree}, {"REPO_ROOT", start->repository}, {"HYDRA_HOME", f_home}};
    for (size_t i = 0; i < sizeof(known) / sizeof(*known); i++) if (strlen(known[i].name) == length && !strncmp(known[i].name, name, length)) return known[i].value;
    return NULL;
}
static void fill(struct hydra_text *out, const char *text, const struct start *start) {
    for (const char *at; (at = strstr(text, "${")); text = at) {
        size_t length = strcspn(at + 2, "}"); const char *value = at[2 + length] ? variable(start, at + 2, length) : NULL;
        hydra_text_format(out, "%.*s%s", (int)(at - text), text, value ? value : "${");
        at += value ? length + 3 : 2;
    }
    hydra_text_add(out, text);
}
/* The settings of the worktree itself add to those of the template. */
static void add_own(struct hydra_text *out, const struct start *start) {
    static const char *const names[] = {"config.yml", "config.yaml"}; char directory[F_PATH], path[F_PATH], *text = NULL; size_t at = 0;
    if (f_path(directory, sizeof(directory), start->tree, ".hydra")) return;
    while (at < 2 && !f_record_file(directory, names[at])) at++;
    if (at == 2) return;
    if (!f_settings_trusted(start->tree)) { fputs("Warning: skipped untrusted repository template overrides\n", stderr); return; }
    if (!f_path(path, sizeof(path), directory, names[at])) text = f_read(path, TEMPLATE_LIMIT);
    if (text) { hydra_text_add(out, "\n"); hydra_text_add(out, text); } else out->failed = true;
    free(text);
}
char *template_fill(const char *path, const struct start *start) {
    char *text = f_read(path, TEMPLATE_LIMIT); struct hydra_text out = {0};
    if (!text) return NULL;
    fill(&out, text, start); add_own(&out, start);
    free(text);
    return hydra_text_take(&out);
}
