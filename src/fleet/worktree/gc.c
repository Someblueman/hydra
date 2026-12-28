#define _XOPEN_SOURCE 700
#include "fleet/worktree/leftover.h"
#include "fleet/worktree/worktree.h"
#include "fleet/state/heads.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/process.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* --- one worktree --- */

static bool git_removed(const char *path, bool dirty) {
    const char *const args[] = {"worktree", "remove", dirty ? "--force" : path, dirty ? path : NULL, NULL};
    (void)fflush(stdout);
    return !git_run(NULL, STDERR_FILENO, args);
}
/* Git refuses one that got changes since it was looked at. */
static bool collect(struct gc *gc, const char *kind, const char *path, bool dirty) {
    bool done = true;
    fputs(gc->before, stdout);
    if (dirty && !gc->dirty) printf("preserved-dirty\t%s\n", path);
    else if (!gc->apply) printf("would-remove-%s\t%s\n", kind, path);
    else if ((done = git_removed(path, dirty))) { gc->removed++; printf("removed-%s%s\t%s\n", kind, dirty ? "-dirty" : "", path); }
    else printf("failed\t%s\n", path);
    return done;
}

/* --- leftover worktrees --- */

static bool same_place(const char *path, const char *other) {
    char *real = realpath(path, NULL), *also = realpath(other, NULL); bool same = !strcmp(path, other) || (real && also && !strcmp(real, also));
    free(real); free(also);
    return same;
}
static bool collect_leftovers(const struct f_caller *caller, struct gc *gc) {
    struct leftovers left; bool good = leftovers_load(&left) || f_say_no(caller, "read_failed", "run git worktree list in the repository", "the worktrees of this project could not be read"), meant = false;
    for (size_t i = 0; i < left.count && !f_stopped; i++) {
        if (*gc->only && !same_place(left.rows[i].path, gc->only)) continue;
        meant = true;
        if (!collect(gc, "orphan", left.rows[i].path, left.rows[i].dirty)) good = false;
    }
    leftovers_free(&left);
    if (good && *gc->only && !meant) return f_say_no(caller, "not_found", "run hydra gc --policy orphaned --dry-run to list them", "'%s' is not a leftover Hydra worktree", gc->only);
    return good;
}
bool gc_leftovers(const struct f_caller *caller, struct gc *gc) {
    char lock[96]; bool good;
    if (f_format(lock, sizeof(lock), "worktree_project_%s", caller->project)) return false;
    if (!f_lock(lock, "orphaned worktree GC")) return f_say_no(caller, "busy", "try again in a moment", "another command is changing the worktrees of this project");
    good = collect_leftovers(caller, gc);
    f_unlock(lock);
    return good;
}

/* --- the worktrees of stopped heads --- */

static bool stopped_tree(const char *head, char tree[F_PATH]) {
    if (!f_record_is(head, "desired-state", "stopped")) return false;
    f_record_copy(head, "worktree", tree, F_PATH);
    return *tree && f_record_directory(tree, ".");
}
/* Most stopped heads have no worktree any more. That is seen without the lock;
 * the head may come back meanwhile, so both are read again under it. */
static bool collect_stopped(const struct f_caller *caller, struct gc *gc, const char *directory, const char *id) {
    char tree[F_PATH], lock[96]; bool good = true;
    if (!stopped_tree(directory, tree)) return true;
    if (f_format(lock, sizeof(lock), "head_%s", id)) return false;
    if (!f_lock(lock, "stopped worktree GC")) return f_say_no(caller, "busy", "try again in a moment", "another command is changing the head %s", id);
    if (stopped_tree(directory, tree)) good = collect(gc, "stopped", tree, tree_holds_work(tree));
    f_unlock(lock);
    return good;
}
static bool gc_stopped(const struct f_caller *caller, struct gc *gc) {
    char heads[F_PATH], head[F_PATH]; struct f_names names; bool good = true;
    if (f_path(heads, sizeof(heads), caller->records, "heads") || !f_names_load(&names, heads, "head_")) return f_say_failed(caller);
    for (size_t i = 0; i < names.count && !f_stopped; i++)
        if (f_path(head, sizeof(head), heads, names.names[i]) || !collect_stopped(caller, gc, head, names.names[i])) good = false;
    f_names_free(&names);
    return good;
}

/* --- hydra gc --- */

int gc_command(int argc, char **argv) {
    static const char *const policies[] = {"orphaned", "stopped", "archives", NULL};
    struct f_caller caller = {.command = "gc"}; struct gc gc = {.only = "", .before = ""}; const char *policy = NULL; int64_t days = 30; bool dry = false, good;
    const struct f_option options[] = {{.name = "--policy", .text = &policy, .words = policies}, {.name = "--older-than", .number = &days, .most = 999999}, {.name = "--path", .text = &gc.only},
        {.name = "--apply", .flag = &gc.apply}, {.name = "--include-dirty", .flag = &gc.dirty}, {.name = "--dry-run", .flag = &dry}, {.name = NULL}};
    f_caller_json(&caller, &argc, argv);
    if (!f_options(&caller, options, argc, argv)) return 1;
    if (!policy) return f_say_no(&caller, "invalid_input", "choose orphaned, stopped, or archives", "a known policy is required") ? 0 : 1;
    if (*gc.only && strcmp(policy, "orphaned")) return f_say_no(&caller, "invalid_input", "run hydra gc --policy orphaned --dry-run", "--path applies only to --policy orphaned") ? 0 : 1;
    if (dry) gc.apply = false;
    if (!f_caller_project(&caller)) return 1;
    if (!strcmp(policy, "archives")) return gc_archives(gc.apply, (long long)days);
    good = !strcmp(policy, "orphaned") ? gc_leftovers(&caller, &gc) : gc_stopped(&caller, &gc);
    return f_stopped ? 128 + (int)f_stopped : good ? 0 : 1;
}

/* --- for the control centre --- */

static void print_field(const char *text) {
    for (; *text; text++) putchar(strchr("\t\r\n", *text) ? ' ' : *text);
}
/* R rows, asked for only while a worktree directory without a head record is
 * there. The label is "<branch> (<path>), <size>"; the path by itself is what
 * a removal passes to gc --path. Outside a project there are none. */
int leftover_rows_command(int argc, char **argv) {
    struct leftovers left; char size[32];
    (void)argc; (void)argv;
    if (leftovers_load(&left)) leftovers_measure_cached(&left);
    for (size_t i = 0; i < left.count; i++) {
        const struct leftover *row = &left.rows[i];
        leftover_size(row, size);
        printf("R\torphan-worktree%s\t", row->dirty ? "-dirty" : "");
        print_field(strcmp(row->branch, "-") ? row->branch : "detached HEAD"); fputs(" (", stdout); print_field(row->path); printf("), %s\t", size); print_field(row->path);
        puts("\texact\thydra gc --policy orphaned --dry-run");
    }
    leftovers_free(&left);
    return 0;
}
