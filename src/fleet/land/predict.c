#define _XOPEN_SOURCE 700
#include "fleet/land/merge.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include <stdlib.h>
#include <string.h>

#define OID 72

/* The file that a line such as "  our    100644 <object> <path>" names. */
static bool names_file(const char *line, char **path) {
    static const char *const sides[] = {"  base ", "  our ", "  their "}; char mode[16], oid[OID];
    for (size_t i = 0; i < 3; i++) {
        int end = 0; const char *rest = line + strlen(sides[i]);
        if (strncmp(line, sides[i], strlen(sides[i])) || sscanf(rest, "%15s %71s %n", mode, oid, &end) != 2 || !end) continue;
        free(*path); *path = strdup(rest + end);
        return *path != NULL;
    }
    return true;
}
/* Git before 2.38 says what a merge would look like, but not its conflicts:
 * they are the files with conflict markers. */
static bool conflicts_by_markers(const char *tree, const char *left, const char *right, struct f_names *found) {
    struct git git; char *base = git_answer(tree, (const char *const[]){"merge-base", left, right, NULL}), *line = NULL, *path = NULL; size_t size = 0; bool good = base != NULL;
    if (!good || !git_open(&git, tree, -1, (const char *const[]){"-c", "core.quotePath=false", "merge-tree", base, left, right, NULL})) { free(base); return false; }
    while (good && getline(&line, &size, git.out) > 0) {
        line[strcspn(line, "\n")] = '\0';
        /* The files of the next part come after its title. */
        if (*line >= 'a' && *line <= 'z') { free(path); path = NULL; }
        good = names_file(line, &path) && (!path || strncmp(line, "+<<<<<<< ", 9) || names_add(found, path));
    }
    free(line); free(path); free(base);
    return !git_close(&git) && good;
}
bool merge_conflicts(const char *tree, const char *left, const char *right, struct f_names *found) {
    struct f_names names = {0}; struct git git; int status; bool good;
    if (!git_open(&git, tree, -1, (const char *const[]){"merge-tree", "--write-tree", "-z", "--name-only", "--no-messages", left, right, NULL})) return false;
    good = names_read(&names, git.out);
    status = git_close(&git);
    /* The first is the tree of the merge. */
    for (size_t i = 1; good && status == 1 && i < names.count; i++) good = names_add(found, names.names[i]);
    f_names_free(&names);
    return good && (status == 0 || status == 1 || conflicts_by_markers(tree, left, right, found));
}
bool merge_would_conflict(const char *tree, const char *left, const char *right) {
    struct f_names found = {0}; bool known = merge_conflicts(tree, left, right, &found), any = found.count > 0;
    f_names_free(&found);
    return !known || any;
}
