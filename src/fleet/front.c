#define _XOPEN_SOURCE 700
#include "fleet/front.h"
#include "fleet/commands/commands.h"
#include "fleet/fleet.h"
#include "fleet/state/heads.h"
#include "fleet/support/files.h"
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* --- where the user and Hydra's state live --- */

static bool is_directory(const char *path) { struct stat info; return path && *path && !stat(path, &info) && S_ISDIR(info.st_mode); }
/* A missing HOME is looked up. Without one, only an explicit HYDRA_HOME says
 * where the state is. */
static bool find_user_home(void) {
    const char *home = getenv("HOME"), *state = getenv("HYDRA_HOME"); const struct passwd *user;
    if (is_directory(home)) return true;
    if ((user = getpwuid(getuid())) && is_directory(user->pw_dir)) return !setenv("HOME", user->pw_dir, 1);
    if (state && *state) return !setenv("HOME", home && *home ? home : "/nonexistent", 1);
    fprintf(stderr, "Error: HOME is not an existing directory: '%s'\nNext: set HOME, or set HYDRA_HOME to a directory for Hydra's state\n", home ? home : "");
    return false;
}
static bool not_writable(const char *path) { fprintf(stderr, "Error: HYDRA_HOME is not writable: %s\n", path); return false; }
/* Commands started from here can work elsewhere, so the path is made whole. A
 * new directory gets its mode explicitly: below one with a default ACL the
 * umask is ignored. An existing one keeps its mode. */
static bool find_state_home(void) {
    char path[F_PATH], *whole; bool done; const char *named = getenv("HYDRA_HOME");
    if (named && *named ? f_copy(path, sizeof(path), named) : f_path(path, sizeof(path), getenv("HOME"), ".hydra")) return not_writable(named ? named : "");
    if (!is_directory(path) && !f_mkdirs(path)) (void)chmod(path, 0700);
    if (!is_directory(path)) {
        (void)not_writable(path);
        fputs("Next: export HYDRA_HOME=\"$HOME/.hydra\" and ensure that directory is writable, or see README Quick Start\n", stderr);
        return false;
    }
    if (access(path, W_OK) || !(whole = realpath(path, NULL))) {
        (void)not_writable(path);
        fprintf(stderr, "Next: chmod u+w \"%s\" or export HYDRA_HOME to a writable directory (see README Quick Start)\n", path);
        return false;
    }
    done = !setenv("HYDRA_HOME", whole, 1);
    free(whole);
    return done;
}

/* --- the words --- */

/* The commands of the user; all others are what the parts of Hydra say to each
 * other. */
static bool known(const char *name) {
    static const char *const names[] = {
        "adapter", "admission", "agent", "broadcast", "capabilities", "claim", "cleanup", "collision", "context", "cycle-layout", "dashboard", "dashboard-exit",
        "diff", "doctor", "du", "epic", "events", "exec", "fleet", "fleet-local", "gate", "gc", "goal", "group", "init", "integrate", "kill", "land", "lifecycle",
        "list", "notify", "outcome", "path", "plan", "pool", "pr", "provenance", "recv", "regenerate", "remote", "reply", "resource", "resume", "review",
        "schedule", "scope", "send", "snapshot", "spawn", "state", "status", "switch", "sync", "tail", "template", "tui", "wait", "wait-idle", "wake", "workflow", "worktree"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) if (!strcmp(name, names[i])) return true;
    return false;
}
static bool one_of(const char *word, const char *const words[]) {
    while (*words && strcmp(word, *words)) words++;
    return *words != NULL;
}
static bool in_checkout(void) {
    char *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"--is-inside-work-tree", NULL}, *answer = f_answer_line(argv); bool inside = answer != NULL;
    free(answer);
    return inside;
}
/* Puts a word before the command. The list lives as long as the program. */
static bool insert(int *argc, char ***argv, const char *word) {
    char **longer = calloc((size_t)*argc + 2, sizeof(*longer));
    if (!longer) return false;
    longer[0] = (*argv)[0]; longer[1] = (char *)word;
    for (int i = 1; i < *argc; i++) longer[i + 1] = (*argv)[i];
    *argv = longer; (*argc)++;
    return true;
}
/* Help and completions, which need no state. */
static bool answered(int argc, char **argv, int *status) {
    static const char *const help[] = {"help", "-h", "--help", NULL}, *const asks[] = {"-h", "--help", NULL};
    if (argc > 2 && one_of(argv[2], asks) && (*status = help_command(1, argv + 1)) != COMMAND_HELP_OWN) return true;
    if (one_of(argv[1], help)) { *status = help_command(0, NULL); return true; }
    if (!strcmp(argv[1], "completion")) { *status = completion_command(argc - 2, argv + 2); return true; }
    if (known(argv[1])) return false;
    fprintf(stderr, "Error: Unknown command '%s'\nRun 'hydra help' for usage information\n", argv[1]);
    *status = 1;
    return true;
}
bool front_words(int *argc, char ***argv, int *status) {
    static char *centre[] = {(char *)"hydra", (char *)"tui", NULL}, brief[] = "--short", *shortly[] = {brief, NULL};
    if (*argc < 2 || !*(*argv)[1]) {
        /* In a repository with a terminal it opens the control centre. */
        if (!isatty(0) || !isatty(1) || !in_checkout()) { *status = help_command(1, shortly); return false; }
        *argc = 2; *argv = centre;
    }
    if (answered(*argc, *argv, status)) return false;
    *status = 1;
    if (!find_user_home() || !find_state_home()) return false;
    return (strcmp((*argv)[1], "send") && strcmp((*argv)[1], "recv")) || insert(argc, argv, "messages");
}
