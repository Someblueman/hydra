#define _XOPEN_SOURCE 700
#include "fleet/project/project.h"
#include "fleet/head/head.h"
#include "fleet/head/start.h"
#include "fleet/profiles/profiles.h"
#include "fleet/state/project.h"
#include "fleet/state/trust.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* What the user asks for, and the project that comes of it. */
struct init {
    struct f_caller by;
    const char *agent, *trees;
    bool plain, trust, shared, force;
    struct profile profile;
    bool chosen;                        /* there is an agent for new heads */
    char root[F_PATH], place[F_PATH];   /* the checkout; where worktrees go */
};

/* --- checks, before anything is written --- */

static bool find_checkout(struct init *init) {
    char *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"--show-toplevel", NULL}, *top = f_answer_path(argv), path[F_PATH]; struct stat info;
    bool found = top && *top && !f_copy(init->root, sizeof(init->root), top) && !f_path(path, sizeof(path), init->root, ".hydra");
    free(top);
    if (!found) return f_say_no(&init->by, "not_git_repository", "cd into a repository and retry", "hydra init must run inside a Git repository");
    if (strchr(init->root, '\n')) return f_say_no(&init->by, "unsafe_configuration", "rename the directory and retry", "the path of the repository holds a line break");
    if (!lstat(path, &info) && S_ISLNK(info.st_mode))
        return f_say_no(&init->by, "unsafe_configuration", "replace the link with reviewed regular configuration files", "repository .hydra must not be a symbolic link");
    return true;
}
/* Only a named agent becomes the project's default. Without one the project
 * follows the default for every project, which need not be decided now. */
static bool find_agent(struct init *init) {
    if (init->plain) init->agent = "none";
    if (!*init->agent) { init->chosen = profile_usual(&init->profile); return true; }
    return init->chosen = profile_choose(&init->profile, init->agent);
}
/* Hydra 2.5 and earlier kept this computer's worktree root in .hydra/local.yml,
 * and releases up to 4.0.0 took it from there. Nothing reads that file now.
 * Where no root is known, init stops instead of choosing another than the one
 * the file names. */
static bool old_record(const struct init *init) {
    char path[F_PATH]; struct stat info;
    return !f_path(path, sizeof(path), init->root, ".hydra/local.yml") && !lstat(path, &info) &&
        !f_say_no(&init->by, "unsupported_configuration", "run 'hydra init' with Hydra 4.0.0 first, which imports its worktree root, or delete the file",
            ".hydra/local.yml is a host-local record from Hydra 2.5 or earlier, which this release does not read");
}
/* The directory the user named, or the one in use. "" is the usual one, whose
 * name has the project's ID, which may not exist yet. */
static bool find_place(struct init *init) {
    char *set = *init->trees ? NULL : f_project_setting("worktree-root"); const char *named = set ? set : init->trees; bool known = *named != '\0', fits;
    fits = !f_format(init->place, sizeof(init->place), "%s%s%s", known && *named != '/' ? init->root : "", known && *named != '/' ? "/" : "", named);
    free(set);
    return known ? fits : !old_record(init);
}
static bool place_allowed(const struct init *init) {
    char usual[F_PATH]; const char *path = *init->place ? init->place : usual, *wrong = f_project_trees(init->root, "project", usual) ? tree_path_wrong(path) : "Path is too long";
    return !wrong || f_say_no(&init->by, "invalid_input", "pass another directory with --worktree-root", "%s: %s", wrong, path);
}

/* --- registration --- */

static bool register_project(struct init *init) {
    if (!f_project_ready(init->root, init->by.project) || (!*init->place && !f_project_trees(init->root, init->by.project, init->place))) return f_say_failed(&init->by);
    return ((!*init->agent || f_project_set(DEFAULT_HEADS, init->profile.name)) && f_project_set("worktree-root", init->place)) || f_say_failed(&init->by);
}
static bool trust(const struct init *init) {
    char digest[F_CONFIG_DIGEST];
    return (f_project_digest(init->root, digest) && f_project_set("trusted-config-hash", digest)) ||
        f_say_no(&init->by, "unsafe_configuration", "use readable regular files and directories without symbolic links or newline-bearing paths", "cannot approve repository configuration");
}

/* --- the shared configuration, the one thing init writes into the checkout --- */

static const char *const template[] = {
    "# Hydra shared repository configuration. Commit this file.",
    "# Hydra runs nothing from it until each host approves its exact content with:",
    "#   hydra init --trust",
    "version: 1",
    "# Commands run inside every new worktree before its session starts.",
    "setup:",
    "#   - npm install",
    "# Windows, panes, and startup commands are documented under \"YAML Config\" in",
    "# docs/USAGE.md."};
#define LINES (sizeof(template) / sizeof(*template))
static bool write_template(const char *directory, const char *path) {
    struct hydra_text text = {0}; char *whole; bool done;
    for (size_t i = 0; i < LINES; i++) hydra_text_format(&text, "%s\n", template[i]);
    whole = hydra_text_take(&text);
    done = whole && (!mkdir(directory, 0777) || errno == EEXIST) && !f_write(path, whole, strlen(whole), true) && !chmod(path, 0644);
    free(whole);
    return done;
}
static bool share(const struct init *init) {
    char directory[F_PATH], path[F_PATH];
    if (f_path(directory, sizeof(directory), init->root, ".hydra") || f_path(path, sizeof(path), directory, "config.yml")) return false;
    if (!init->force && f_present(path) != F_MISSING) return f_say_no(&init->by, "config_exists", "review it, or rerun with --force to replace it", ".hydra/config.yml already exists");
    if (!init->by.json) {
        puts("Writing .hydra/config.yml (shared repository configuration; commit it):");
        for (size_t i = 0; i < LINES; i++) printf("  | %s\n", template[i]);
    }
    return write_template(directory, path) || f_say_no(&init->by, "io_failed", "check the free space and permissions of the checkout", "cannot write .hydra/config.yml");
}

/* --- the answer --- */

static void answer_json(const struct init *init) {
    printf("{\"schema_version\":1,\"ok\":true,\"command\":\"init\",\"data\":{\"project_id\":\"%s\",\"profile\":", init->by.project);
    f_print_json_or_null(init->chosen ? init->profile.name : ""); fputs(",\"worktree_root\":", stdout); f_print_json(init->place);
    printf(",\"trusted\":%s}}\n", init->trust ? "true" : "false");
}
static void answer(const struct init *init) {
    char digest[F_CONFIG_DIGEST]; bool trusted = init->trust || f_project_trusted(init->root), without = !f_project_digest(init->root, digest) || !strcmp(digest, "none");
    printf("Ready: %s (agent: %s). Worktrees go in %s. %s\n  project id: %s\n", strrchr(init->root, '/') + 1, init->chosen ? init->profile.name : "none chosen; set one with hydra agent default <name>",
        init->place, trusted ? "Repository config trusted." : without ? "No repository config." : "Repository config not trusted.", init->by.project);
    if (!trusted && !without) puts("  Next: review .hydra/, then run 'hydra init --trust'");
}
int init_command(int argc, char **argv) {
    struct init init = {.by = {.command = "init"}, .agent = "", .trees = ""};
    const struct f_option options[] = {{.name = "--profile", .text = &init.agent}, {.name = "--no-agent", .flag = &init.plain}, {.name = "--trust", .flag = &init.trust},
        {.name = "--worktree-root", .text = &init.trees}, {.name = "--write-shared-config", .flag = &init.shared}, {.name = "--force", .flag = &init.force}, {.name = NULL}};
    f_caller_json(&init.by, &argc, argv);
    if (!f_options(&init.by, options, argc, argv) || !find_checkout(&init) || !find_place(&init) || !place_allowed(&init) || !find_agent(&init)) return 1;
    if (!register_project(&init) || (init.shared && !share(&init)) || (init.trust && !trust(&init))) return 1;
    if (init.by.json) answer_json(&init); else answer(&init);
    return 0;
}
