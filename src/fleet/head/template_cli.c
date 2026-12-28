#define _XOPEN_SOURCE 700
#include "fleet/head/head.h"
#include "fleet/head/helper.h"
#include "fleet/head/spawn.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* hydra template: settings that hydra spawn --template starts from. */

static const struct f_caller by = {.command = "template"};

static const char *const minimal =
    "description: \"Template description\"\n\nlayout: default\n# ai_tool: claude\n\n"
    "# setup:\n#   - npm install\n#   - cp .env.example .env\n\n# startup:\n#   - git status\n";

static bool directory_of(char directory[F_PATH]) { return f_record_make(f_home, "templates") && !f_path(directory, F_PATH, f_home, "templates"); }

/* The length of the name before .yml or .yaml; 0 for another file. */
static size_t name_length(const char *file) {
    const char *dot = strrchr(file, '.');
    return dot && (!strcmp(dot, ".yml") || !strcmp(dot, ".yaml")) ? (size_t)(dot - file) : 0;
}
static int list(void) {
    char directory[F_PATH], path[F_PATH]; struct f_names files; size_t shown = 0; const char *before = "";
    if (!directory_of(directory) || !f_names_load(&files, directory, "")) { (void)f_say_failed(&by); return 1; }
    for (size_t i = 0; i < files.count; i++) {
        const char *file = files.names[i]; size_t length = name_length(file); char *about;
        /* a.yaml and a.yml are one template. */
        if (!length || !f_record_file(directory, file) || (name_length(before) == length && !strncmp(before, file, length)) || f_path(path, sizeof(path), directory, file)) continue;
        about = template_field(path, "description");
        if (!shown++) puts("Available templates:");
        printf("  %.*s%s%s\n", (int)length, file, about && *about ? " - " : "", about ? about : "");
        free(about); before = file;
    }
    if (!shown) puts("No templates found\nCreate one with: hydra template create <name>");
    f_names_free(&files);
    return 0;
}

/* The settings of the head whose terminal this is. */
static bool own_settings(char path[F_PATH]) {
    static const char *const files[] = {".hydra/config.yml", ".hydra/config.yaml"}; char *branch = f_own_branch(), tree[F_PATH] = ""; struct f_head head; bool found = false;
    if (branch && f_head_of_branch(branch, &head)) {
        f_record_copy(head.directory, "worktree", tree, sizeof(tree));
        if (!*tree && !f_project_tree(head.project, head.id, tree)) *tree = '\0';
    }
    for (size_t i = 0; *tree && !found && i < 2; i++) found = f_record_file(tree, files[i]) && !f_path(path, F_PATH, tree, files[i]);
    free(branch);
    return found;
}
static char *contents(const char *name) {
    struct hydra_text text = {0}; time_t now = time(NULL); struct tm local; char when[32] = "", source[F_PATH], *settings = NULL; bool own = own_settings(source);
    if (localtime_r(&now, &local)) (void)strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &local);
    hydra_text_format(&text, "# Template: %s\n# Created: %s\n", name, when);
    if (own) {
        if ((settings = f_read(source, F_LIMIT))) hydra_text_format(&text, "# Source: %s\n\n%s", source, settings); else text.failed = true;
        free(settings);
    } else hydra_text_add(&text, minimal);
    return hydra_text_take(&text);
}
static bool fine_name(const char *name) {
    return strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == strlen(name) ||
        f_say_no(&by, "invalid_input", "run hydra template create <name>", "Template name must be alphanumeric, dash, or underscore only");
}
static int refused(void) { fputs("Aborted\n", stderr); return 1; }
static bool quiet(void) { const char *set = getenv("HYDRA_NONINTERACTIVE"); return set && *set; }
static int create(const char *name) {
    char directory[F_PATH], path[F_PATH], *text; int status = 1;
    if (!fine_name(name)) return 1;
    if (!directory_of(directory) || f_format(path, sizeof(path), "%s/%s.yml", directory, name)) { (void)f_say_failed(&by); return 1; }
    if (f_present(path) != F_MISSING && !quiet() && !confirmed("Template '%s' already exists. Overwrite?", name)) return refused();
    text = contents(name);
    if (text && !f_write(path, text, strlen(text), true)) { printf("Created template: %s\n", path); status = 0; } else (void)f_say_failed(&by);
    free(text);
    return status;
}
static int show(const char *path) {
    char *text = f_read(path, F_LIMIT);
    if (!text) { (void)f_say_failed(&by); return 1; }
    fputs(text, stdout);
    free(text);
    return 0;
}
static int edit(const char *path) {
    const char *editor = getenv("EDITOR"); char *argv[] = {(char *)(editor && *editor ? editor : "vi"), (char *)path, NULL};
    return helper_run(argv);
}
static int forget(const char *name, const char *path, bool force) {
    if (!force && !quiet() && !confirmed("Delete template '%s'?", name)) return refused();
    if (unlink(path)) { (void)f_say_failed(&by); return 1; }
    printf("Deleted template: %s\n", name);
    return 0;
}
static int help(void) {
    printf("hydra template - Manage session templates\n\nUsage:\n"
        "  hydra template list              List available templates\n"
        "  hydra template create <name>     Save current config as template\n"
        "  hydra template show <name>       Display template contents\n"
        "  hydra template edit <name>       Edit template in $EDITOR\n"
        "  hydra template delete <name>     Delete a template\n"
        "                                   Options: -f, --force\n\n"
        "Templates are stored in: %s/templates/\n", f_home);
    return 0;
}

enum action { LIST, CREATE, SHOW, DELETE, EDIT, HELP };
static int on_one(enum action action, int argc, char **argv) {
    static const char *const names[] = {"list", "create", "show", "delete", "edit"}; bool force = false; char path[F_PATH];
    const struct f_option options[] = {{.name = "-f", .flag = &force}, {.name = "--force", .flag = &force}, {.name = NULL}}, *const none = &options[2];
    if (!f_options_among(&by, action == DELETE ? options : none, &argc, argv)) return 1;
    if (argc != 1 || !*argv[0]) {
        (void)f_say_no(&by, "invalid_input", "run hydra template help", argc > 1 ? "hydra template %s takes one name" : "hydra template %s needs a template name", names[action]);
        return 1;
    }
    if (action == CREATE) return create(argv[0]);
    if (!template_find(argv[0], path)) return 1;
    return action == SHOW ? show(path) : action == EDIT ? edit(path) : forget(argv[0], path, force);
}
int template_command(int argc, char **argv) {
    static const struct { const char *name; enum action action; } words[] = {{"list", LIST}, {"ls", LIST}, {"create", CREATE}, {"show", SHOW}, {"view", SHOW},
        {"delete", DELETE}, {"rm", DELETE}, {"edit", EDIT}, {"help", HELP}, {"-h", HELP}, {"--help", HELP}, {"", HELP}};
    const char *word = argc ? argv[0] : "";
    for (size_t i = 0; i < sizeof(words) / sizeof(*words); i++) {
        if (strcmp(words[i].name, word)) continue;
        if (words[i].action == HELP) return help();
        return words[i].action == LIST ? list() : on_one(words[i].action, argc - 1, argv + 1);
    }
    (void)f_say_no(&by, "invalid_input", "run hydra template help", "Unknown subcommand '%s'", word);
    return 1;
}
