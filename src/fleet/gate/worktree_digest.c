#define _XOPEN_SOURCE 700
#include "fleet/gate/gate.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/process.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool own_run(const char *tree, const struct git_own *own, const char *const args[], char *line, size_t size) {
    struct git git; bool good;
    if (!git_open_own(&git, tree, own, -1, args)) return false;
    good = !line || fgets(line, (int)size, git.out);
    if (good && line) line[strcspn(line, "\n")] = '\0';
    return !git_close(&git) && good;
}
/* A tree names only the commit of a submodule, so its content is added. */
static bool add_submodules(const char *tree, const struct git_own *own, struct hydra_text *digests, size_t *count) {
    struct git git; char *entry = NULL, *name, path[F_PATH], inside[F_PATH], digest[GATE_DIGEST]; size_t size = 0; bool good = true;
    if (!git_open_own(&git, tree, own, -1, (const char *const[]){"ls-files", "-s", "-z", NULL})) return false;
    while (good && getdelim(&entry, &size, '\0', git.out) > 0) {
        if (strncmp(entry, "160000 ", 7) || !(name = strchr(entry, '\t'))) continue;
        good = !f_path(path, sizeof(path), tree, name + 1) && !f_path(inside, sizeof(inside), path, ".git");
        if (!good || f_present(inside) != F_FOUND) continue;
        if ((good = worktree_digest(path, digest))) { hydra_text_format(digests, "%s\n", digest); ++*count; }
    }
    free(entry);
    return !git_close(&git) && good;
}
static bool digest_of_text(const char *text, char digest[GATE_DIGEST]) {
    char *argv[] = {(char *)"git", (char *)"hash-object", (char *)"--stdin", NULL}; struct f_capture cap = {0}; bool good;
    good = !f_run(argv, text, strlen(text), 30, &cap) && !cap.status && cap.out && *cap.out;
    if (good) { cap.out[strcspn(cap.out, "\n")] = '\0'; good = !f_copy(digest, GATE_DIGEST, cap.out); }
    f_capture_free(&cap);
    return good;
}
static bool digest_with(const char *tree, const struct git_own *own, char digest[GATE_DIGEST]) {
    struct hydra_text text = {0}; char *digests; size_t submodules = 0;
    bool good = own_run(tree, own, (const char *const[]){"add", "-A", NULL}, NULL, 0) && own_run(tree, own, (const char *const[]){"write-tree", NULL}, digest, GATE_DIGEST);
    if (good) { hydra_text_format(&text, "%s\n", digest); good = add_submodules(tree, own, &text, &submodules); }
    digests = hydra_text_take(&text);
    good = good && digests && (!submodules || digest_of_text(digests, digest));
    free(digests);
    return good;
}
bool worktree_digest(const char *tree, char digest[GATE_DIGEST]) {
    const char *directory = getenv("TMPDIR"); char scratch[F_PATH]; struct git_own own; bool good;
    if (f_format(scratch, sizeof(scratch), "%s/hydra-worktree.XXXXXX", directory && *directory ? directory : "/tmp") || !mkdtemp(scratch)) return false;
    good = git_own_start(&own, tree, scratch) && digest_with(tree, &own, digest);
    (void)f_remove_tree(scratch);
    return good;
}
