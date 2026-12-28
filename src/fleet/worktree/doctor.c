#define _XOPEN_SOURCE 700
#include "fleet/worktree/worktree.h"
#include "fleet/claims/claims.h"
#include "fleet/state/locks.h"
#include "fleet/state/project.h"
#include "fleet/state/sessions.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* hydra worktree doctor: what git knows about the worktrees of heads, and
 * what their records say, brought back together. */

static bool misused(const struct f_caller *caller, const char *what, const char *word) { return f_say_no(caller, "invalid_input", "run hydra worktree --help", "%s%s", what, word); }
static bool has_words(const struct f_caller *caller, int argc, char **argv, int most) {
    return argc <= most || misused(caller, "unexpected argument: ", argv[most]);
}
/* What git prints goes on to the user. */
static bool show(const char *const args[]) {
    struct git git; int byte;
    if (!git_open(&git, NULL, STDERR_FILENO, args)) return false;
    while ((byte = fgetc(git.out)) != EOF) putchar(byte);
    return !git_close(&git);
}
static bool failed(const struct f_caller *caller, const char *what) { return f_say_no(caller, "git_failed", "see what git says above", "git could not %s", what); }

/* --- status and prune --- */

static bool status(struct subject *subject, int argc, char **argv) {
    static const char *const args[] = {"worktree", "list", "--porcelain", NULL};
    return has_words(&subject->by, argc, argv, 0) && (show(args) || failed(&subject->by, "list the worktrees"));
}
static bool prune(struct subject *subject, int argc, char **argv) {
    static const char *const dry[] = {"worktree", "prune", "--dry-run", "--verbose", NULL}, *const real[] = {"worktree", "prune", "--verbose", NULL};
    char lock[96]; bool apply = false, done;
    const struct f_option options[] = {{.name = "--apply", .flag = &apply}, {.name = NULL}};
    if (!f_options(&subject->by, options, argc, argv)) return false;
    if (!apply) return show(dry) || failed(&subject->by, "look for worktrees to prune");
    if (!f_caller_project(&subject->by) || f_format(lock, sizeof(lock), "worktree_project_%s", subject->by.project)) return false;
    if (!f_lock(lock, "worktree prune")) return f_say_no(&subject->by, "busy", "try again in a moment", "another command is changing the worktrees of this project");
    done = show(real) || failed(&subject->by, "prune the worktrees");
    f_unlock(lock);
    return done;
}

/* --- lock and unlock --- */

static bool head_first(struct subject *subject, int argc, char **argv, const char *action) {
    if (!argc || !*argv[0] || *argv[0] == '-') return misused(&subject->by, action, " requires a head");
    return true;
}
static bool lock_tree(struct subject *subject, int argc, char **argv) {
    const char *reason = NULL; bool dry = false;
    const struct f_option options[] = {{.name = "--reason", .text = &reason}, {.name = "--dry-run", .flag = &dry}, {.name = NULL}};
    if (!head_first(subject, argc, argv, "doctor lock") || !f_options(&subject->by, options, argc - 1, argv + 1) || !subject_load(subject, argv[0])) return false;
    if (dry) { printf("would-lock\t%s\n", subject->worktree); return true; }
    const char *const args[] = {"worktree", "lock", reason ? "--reason" : subject->worktree, reason, subject->worktree, NULL}, *const plain[] = {"worktree", "lock", subject->worktree, NULL};
    return !git_run(NULL, STDERR_FILENO, reason ? args : plain) || failed(&subject->by, "lock the worktree");
}
static bool unlock_tree(struct subject *subject, int argc, char **argv) {
    bool dry = false; const struct f_option options[] = {{.name = "--dry-run", .flag = &dry}, {.name = NULL}};
    if (!head_first(subject, argc, argv, "doctor unlock") || !f_options(&subject->by, options, argc - 1, argv + 1) || !subject_load(subject, argv[0])) return false;
    if (dry) { printf("would-unlock\t%s\n", subject->worktree); return true; }
    const char *const args[] = {"worktree", "unlock", subject->worktree, NULL};
    return !git_run(NULL, STDERR_FILENO, args) || failed(&subject->by, "unlock the worktree");
}

/* --- move --- */

/* The new path as the user's directory has it, before git runs elsewhere. */
static bool new_place(const struct f_caller *caller, const char *path, char target[F_PATH]) {
    char parent[F_PATH], *slash, *real; const char *name; bool good;
    if (f_copy(parent, sizeof(parent), path)) return false;
    while (strlen(parent) > 1 && parent[strlen(parent) - 1] == '/') parent[strlen(parent) - 1] = '\0';
    slash = strrchr(parent, '/'); name = slash ? slash + 1 : parent;
    if (!*name || !strcmp(name, ".") || !strcmp(name, "..") || strpbrk(name, "\t\r\n")) return misused(caller, "this cannot be the path of a worktree: ", path);
    if (slash) *slash = '\0';
    real = realpath(!slash ? "." : *parent ? parent : "/", NULL);
    good = real && !f_format(target, F_PATH, "%s/%s", strcmp(real, "/") ? real : "", name);
    free(real);
    if (!good) return f_say_no(caller, "not_found", "make the directory first", "the directory of %s is not there", path);
    return f_present(target) == F_MISSING || f_say_no(caller, "exists", "name a path that is free", "%s is there already", target);
}
static bool untouched(const struct subject *subject) {
    static const char *const args[] = {"status", "--porcelain=v1", NULL}; struct git git; bool changes;
    if (!f_record_directory(subject->worktree, ".")) return f_say_no(&subject->by, "worktree_unavailable", "bring it back with hydra resume", "the worktree of '%s' is not there", subject->branch);
    if (!git_open(&git, subject->worktree, STDERR_FILENO, args)) return false;
    changes = fgetc(git.out) != EOF;
    if (git_close(&git)) return failed(&subject->by, "say whether the worktree has changes; nothing was changed");
    return !changes || f_say_no(&subject->by, "dirty_worktree", "commit it there or undo it", "head '%s' has dirty or untracked work; nothing was changed", subject->branch);
}
static bool at_rest(const struct subject *subject) {
    char session[256];
    f_record_copy(subject->head.directory, "session", session, sizeof(session));
    if (*session && strcmp(session, "-") && f_session_there(session, subject->head.project)) return f_say_no(&subject->by, "still_running", "stop it, then move it", "stop the tmux session before moving its worktree");
    return f_record_is(subject->head.directory, "desired-state", "stopped") || f_say_no(&subject->by, "still_running", "hydra cleanup marks heads whose terminal is gone", "mark the head stopped before moving its worktree");
}
static bool moved(const struct subject *subject, const char *target) {
    const char *const there[] = {"worktree", "move", subject->worktree, target, NULL}, *const back[] = {"worktree", "move", target, subject->worktree, NULL};
    if (git_run(NULL, STDERR_FILENO, there)) return failed(&subject->by, "move the worktree");
    if (f_record_put(subject->head.directory, "worktree", target)) return true;
    (void)git_run(NULL, -1, back);
    return f_say_failed(&subject->by);
}
static bool move_tree(struct subject *subject, int argc, char **argv) {
    char target[F_PATH], lock[96]; bool dry = false, done; const struct f_option options[] = {{.name = "--dry-run", .flag = &dry}, {.name = NULL}};
    if (argc < 2 || !*argv[0] || !*argv[1] || *argv[0] == '-' || *argv[1] == '-') return misused(&subject->by, "doctor move requires a head and a path", "");
    if (!f_options(&subject->by, options, argc - 2, argv + 2) || !subject_load(subject, argv[0]) || !new_place(&subject->by, argv[1], target)) return false;
    if (f_format(lock, sizeof(lock), "head_%s", subject->head.id)) return false;
    if (!f_lock(lock, "worktree path move")) return f_say_no(&subject->by, "busy", "try again in a moment", "another command is changing the head '%s'", subject->branch);
    done = at_rest(subject) && untouched(subject);
    if (done && dry) printf("would-move\t%s\t%s\n", subject->worktree, target);
    else done = done && moved(subject, target);
    f_unlock(lock);
    return done;
}

/* --- repair --- */

/* Git complains about a broken link and mends it in the same run; the second
 * one tells whether it is good. */
static bool mended(const char *head, const char *id, const char *tree) {
    const char *const args[] = {"worktree", "repair", tree, NULL}; char lock[96]; bool good;
    if (f_format(lock, sizeof(lock), "head_%s", id) || !f_lock(lock, "worktree repair")) return false;
    (void)git_run(NULL, -1, args);
    good = !git_run(NULL, STDERR_FILENO, args) && f_record_put(head, "worktree", tree);
    f_unlock(lock);
    if (good) printf("repaired\t%s\n", tree);
    return good;
}
static bool repair_one(const char *root, const char *head, const char *id, bool apply) {
    char path[F_PATH], whole[F_PATH], *real; bool good;
    f_record_copy(head, "worktree", path, sizeof(path));
    if (!*path) return true;
    /* An older move could save a path as seen from the checkout. */
    if (*path == '/' ? f_copy(whole, sizeof(whole), path) : f_path(whole, sizeof(whole), root, path)) return false;
    if (!f_record_directory(whole, ".")) {
        /* The worktree of a removed head is gone; that of a stopped one is not. */
        if (f_record_is(head, "desired-state", "stopped")) return true;
        printf("missing\t%s\n", path);
        return false;
    }
    real = *path == '/' ? strdup(path) : realpath(whole, NULL);
    good = real != NULL;
    if (good && apply) good = mended(head, id, real); else if (good) printf("would-repair\t%s\n", real);
    free(real);
    return good;
}
static bool repair(struct subject *subject, int argc, char **argv) {
    char root[F_PATH], heads[F_PATH], head[F_PATH]; struct f_names names; bool apply = false, dry = false, good = true;
    const struct f_option options[] = {{.name = "--apply", .flag = &apply}, {.name = "--dry-run", .flag = &dry}, {.name = NULL}};
    if (!f_options(&subject->by, options, argc, argv) || !f_caller_project(&subject->by) || !f_project_checkout(root)) return false;
    if (f_path(heads, sizeof(heads), subject->by.records, "heads") || !f_names_load(&names, heads, "head_")) return f_say_failed(&subject->by);
    for (size_t i = 0; i < names.count; i++)
        if (f_path(head, sizeof(head), heads, names.names[i]) || !repair_one(root, head, names.names[i], apply && !dry)) good = false;
    f_names_free(&names);
    return good;
}

int worktree_command(int argc, char **argv) {
    static const struct { const char *name; bool (*run)(struct subject *subject, int argc, char **argv); } actions[] = {
        {"status", status}, {"lock", lock_tree}, {"unlock", unlock_tree}, {"move", move_tree}, {"repair", repair}, {"prune", prune}};
    struct subject subject = {.by = {.command = "worktree"}}; const char *action;
    f_caller_json(&subject.by, &argc, argv);
    if (!argc || strcmp(argv[0], "doctor")) { f_say_no(&subject.by, "invalid_input", "run hydra worktree doctor <action>", "expected doctor"); return 1; }
    action = argc > 1 ? argv[1] : "status";
    for (size_t i = 0; i < sizeof(actions) / sizeof(*actions); i++)
        if (!strcmp(action, actions[i].name)) return actions[i].run(&subject, argc > 2 ? argc - 2 : 0, argv + 2) ? 0 : 1;
    f_say_no(&subject.by, "invalid_input", "use status, lock, unlock, move, repair, or prune", "unknown doctor action '%s'", action);
    return 1;
}
