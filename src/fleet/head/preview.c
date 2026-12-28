#define _XOPEN_SOURCE 700
#include "fleet/head/head.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

/* What git status says about a worktree, without the lock it would otherwise
 * take to refresh the index: a preview changes nothing. */
struct look { const char *problem; bool tracked, untracked; };
static bool is_top(const char *tree) {
    static const char *const args[] = {"rev-parse", "--show-toplevel", NULL};
    char *top = git_answer(tree, args); bool same = top && !strcmp(top, tree);
    free(top);
    return same;
}
static struct look look_at(const char *tree) {
    static const char *const args[] = {"--no-optional-locks", "status", "--porcelain=v1", "--untracked-files=normal", NULL};
    struct look look = {NULL, false, false}; struct git git; char *line = NULL; size_t size = 0;
    if (!*tree || f_present(tree) != F_FOUND) return (struct look){"recorded path is missing or unreadable", false, false};
    if (!is_top(tree)) return (struct look){"recorded path is not a readable Git worktree", false, false};
    if (!git_open(&git, tree, -1, args)) return (struct look){"Git status could not be read", false, false};
    while (getline(&line, &size, git.out) > 0) if (!strncmp(line, "?? ", 3)) look.untracked = true; else look.tracked = true;
    free(line);
    if (git_close(&git)) look.problem = "Git status could not be read";
    return look;
}
static void show(const struct f_head_row *row) {
    char tree[F_PATH], session[256]; struct look look;
    f_record_copy(row->head.directory, "worktree", tree, sizeof(tree)); f_record_copy(row->head.directory, "session", session, sizeof(session));
    look = look_at(tree);
    printf("\nBranch: %s\nSession: %s\nWorktree: %s\n", row->branch, session, tree);
    if (look.problem) printf("Worktree unavailable: %s.\nUncommitted changes: unknown\nUntracked changes: unknown\nBranch kept.\n", look.problem);
    else printf("Uncommitted changes: %s\nUntracked changes: %s\nBranch kept.\n", look.tracked ? "yes" : "no", look.untracked ? "yes" : "no");
}
void removal_preview(const struct f_heads *heads, const bool *chosen) {
    bool any = false;
    puts("Dry run: no changes will be made.");
    for (size_t i = 0; i < heads->count; i++) if (chosen[i]) { any = true; show(&heads->rows[i]); }
    if (!any) puts("No active Hydra heads selected");
}
