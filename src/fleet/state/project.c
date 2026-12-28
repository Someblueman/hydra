#define _XOPEN_SOURCE 700
#include "fleet/state/project.h"
#include "fleet/state/heads.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/sha256.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

bool f_id_new(const char *kind, const char *seed, char id[64]) {
    static unsigned long made; struct hydra_text text = {0}; struct timespec now; char digest[65], *whole;
    if (clock_gettime(CLOCK_REALTIME, &now)) return false;
    hydra_text_format(&text, "%s|%s|%lld.%09ld|%ld|%lu", kind, seed, (long long)now.tv_sec, now.tv_nsec, (long)getpid(), ++made);
    if (!(whole = hydra_text_take(&text))) return false;
    f_sha256_text(whole, strlen(whole), digest);
    free(whole);
    return !f_format(id, 64, "%s%.20s", kind, digest);
}

/* --- the checkout --- */

static char *common_directory(void) {
    char *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"--git-common-dir", NULL}, *common = f_answer_path(argv), *whole = common && *common ? realpath(common, NULL) : NULL;
    free(common);
    return whole;
}
bool f_project_checkout(char root[F_PATH]) {
    char *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"--show-toplevel", NULL}, *top = f_answer_path(argv); bool found = top && *top && !f_copy(root, F_PATH, top);
    free(top);
    if (!found) fputs("Error: Not in a git repository\nNext: cd into an existing git repo, or create a throwaway repo (see README Quick Start)\n", stderr);
    return found;
}
char *f_project_setting(const char *name) {
    char *common = common_directory(), directory[F_PATH], *value = common && !f_path(directory, sizeof(directory), common, "hydra") ? f_record_text(directory, name) : calloc(1, 1);
    free(common);
    return value;
}
bool f_project_set(const char *name, const char *value) {
    char *common = common_directory(), directory[F_PATH], path[F_PATH]; bool done = common && !f_path(directory, sizeof(directory), common, "hydra");
    free(common);
    if (!done) return false;
    if (value) return !f_mkdirs(directory) && f_record_put(directory, name, value);
    return !f_path(path, sizeof(path), directory, name) && (!unlink(path) || errno == ENOENT);
}

/* --- its ID --- */

/* A link makes the name only when it is free, so of two commands that start in
 * a new repository at once both use the first one's ID. A record that is
 * damaged, or a file system without links, gets it by a rename. */
static bool name_project(const char *directory, const char *id) {
    char path[F_PATH], line[72], known[64];
    if (f_path(path, sizeof(path), directory, "project-id") || f_format(line, sizeof(line), "%s\n", id)) return false;
    if (!f_write(path, line, strlen(line), false)) return true;
    return f_project_id(known) || !f_write(path, line, strlen(line), true);
}
static bool project_id(const char *root, char id[64]) {
    char *common, directory[F_PATH], seed[F_PATH]; bool named;
    if (f_project_id(id)) return true;
    common = common_directory();
    named = common && !f_path(directory, sizeof(directory), common, "hydra") && !f_mkdirs(directory) && !f_copy(seed, sizeof(seed), root) &&
        f_id_new("project_", seed, id) && name_project(directory, id);
    free(common);
    return named && f_project_id(id);
}

/* --- its records --- */

static bool schema_ready(void) {
    char projects[F_PATH];
    if (f_path(projects, sizeof(projects), f_state_root(), "projects") || f_mkdirs(projects)) return false;
    return f_record_file(f_state_root(), "schema-version") ? f_record_is(f_state_root(), "schema-version", "2") : f_record_put(f_state_root(), "schema-version", "2");
}
static bool away_checkout(const char *root) {
    const char *away = strstr(root, "/fleet/away/away_"), *tree = away ? strchr(away + 17, '/') : NULL;
    return tree && !strcmp(tree, "/tree");
}
/* A head's worktree is not the project's checkout, and neither is that of a
 * plan from another computer: the checkout on record stays while it is there. */
static bool keeps_root(const char *directory, const char *root, char known[F_PATH]) {
    char head[F_PATH]; const char *name = strrchr(root, '/'); struct stat info;
    f_record_copy(directory, "repo-root", known, F_PATH);
    if (!away_checkout(root) && (!name || f_format(head, sizeof(head), "%s/heads%s", directory, name) || !f_record_has(head, "worktree"))) return false;
    return *known && !stat(known, &info) && S_ISDIR(info.st_mode);
}
static bool refresh(const char *directory, const char *id, const char *root) {
    char known[F_PATH];
    if (!f_record_is(directory, "project-id", id) || !f_record_make(directory, "heads")) return false;
    return keeps_root(directory, root, known) || !strcmp(known, root) || f_record_put(directory, "repo-root", root);
}
static bool record(const char *directory, const char *id, const char *root) {
    char stage[F_PATH]; bool made;
    if (f_format(stage, sizeof(stage), "%s/projects/.project.XXXXXX", f_state_root()) || !mkdtemp(stage)) return false;
    made = f_record_make(stage, "heads") && f_record_put(stage, "project-id", id) && f_record_put(stage, "repo-root", root) && !rename(stage, directory);
    if (!made) (void)f_remove_tree(stage);
    return made;
}
bool f_project_ready(const char *root, char id[64]) {
    char directory[F_PATH], lock[96]; struct stat info; bool ready;
    if (!project_id(root, id) || !schema_ready() || f_format(directory, sizeof(directory), "%s/projects/%s", f_state_root(), id)) return false;
    if (f_format(lock, sizeof(lock), "project_%s", id) || !f_lock(lock, "state project init")) return false;
    ready = stat(directory, &info) ? record(directory, id, root) : refresh(directory, id, root);
    f_unlock(lock);
    return ready;
}
void f_project_root(const char *id, char root[F_PATH]) {
    char directory[F_PATH];
    *root = '\0';
    if (!f_format(directory, sizeof(directory), "%s/projects/%s", f_state_root(), id)) f_record_copy(directory, "repo-root", root, F_PATH);
}

/* --- worktrees --- */

bool f_project_trees(const char *root, const char *project, char path[F_PATH]) {
    const char *slash = strrchr(root, '/');
    return slash && !f_format(path, F_PATH, "%.*s/.hydra-worktrees/%s", (int)(slash - root), root, project);
}
bool f_project_tree(const char *project, const char *head, char path[F_PATH]) {
    char *set = f_project_setting("worktree-root"), root[F_PATH], trees[F_PATH]; bool made;
    if (set && *set) made = !f_path(path, F_PATH, set, head);
    else made = f_project_checkout(root) && f_project_trees(root, project, trees) && !f_path(path, F_PATH, trees, head);
    free(set);
    return made;
}
