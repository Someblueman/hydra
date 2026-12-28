#define _XOPEN_SOURCE 700
#include "fleet/land/merge.h"
#include "fleet/state/project.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Whether git may hold only a part of the history here, or borrows it from
 * where it can be dropped: a shallow or partial clone, or one with alternates.
 * The same when a fetch may prune the ref that keeps commits, because it writes
 * to refs/hydra or to all of refs. A bundle that builds on commits kept here is
 * not safe there. */
static bool objects_partial(const char *objects) {
    char path[F_PATH]; struct stat info; struct f_names packs = {0}; bool partial;
    if (f_path(path, sizeof(path), objects, "info/alternates") || (!stat(path, &info) && info.st_size)) return true;
    if (f_path(path, sizeof(path), objects, "pack") || !f_names_load(&packs, path, "pack-")) return true;
    partial = false;
    /* Git marks the packs that a partial clone receives. */
    for (size_t i = 0; i < packs.count; i++) {
        size_t length = strlen(packs.names[i]);
        partial = partial || (length > 9 && !strcmp(packs.names[i] + length - 9, ".promisor"));
    }
    f_names_free(&packs);
    return partial;
}
static bool history_borrowed(const char *tree) {
    char *shallow = git_answer(tree, (const char *const[]){"rev-parse", "--is-shallow-repository", NULL}), *objects = git_answer(tree, (const char *const[]){"rev-parse", "--git-path", "objects", NULL}), path[F_PATH]; struct stat info;
    bool whole = shallow && objects && !strcmp(shallow, "false") && !(*objects == '/' ? f_copy(path, sizeof(path), objects) : f_path(path, sizeof(path), tree, objects)) &&
        !stat(path, &info) && S_ISDIR(info.st_mode) && !objects_partial(path);
    free(shallow); free(objects);
    return !whole || !git_run(tree, -1, (const char *const[]){"config", "--get-regexp", "^remote\\..*\\.fetch$", ":refs/(\\*|hydra)", NULL});
}

/* Whether the file is a valid bundle here whose HEAD is that commit. */
static bool bundle_holds(const char *tree, const char *file, const char *commit) {
    struct git git; char *line = NULL; size_t size = 0, length = strlen(commit); bool found = false;
    if (!git_open(&git, tree, -1, (const char *const[]){"bundle", "verify", file, NULL})) return false;
    while (getline(&line, &size, git.out) > 0) found = found || (!strncmp(line, commit, length) && !strcmp(line + length, " HEAD\n"));
    free(line);
    return !git_close(&git) && found;
}
static bool bundle_write(const char *tree, const char *commit, const char *file, const char *without) {
    const char *const part[] = {"--no-replace-objects", "bundle", "create", file, "HEAD", "--not", without, NULL}, *const whole[] = {"bundle", "create", file, "HEAD", NULL};
    return !git_run(tree, -1, without ? part : whole) && !chmod(file, 0600) && bundle_holds(tree, file, commit);
}
/* The commits since the one shared with the other, at least the last one. */
static bool bundle_part(const char *tree, const char *commit, const char *other, const char *file, const char *ref) {
    char *base = git_answer(tree, (const char *const[]){"--no-replace-objects", "merge-base", commit, other, NULL}), without[COMMIT + 2]; bool good;
    /* Git refuses an empty bundle, so nothing new still saves one commit. */
    good = base && !f_format(without, sizeof(without), "%s%s", base, strcmp(base, commit) ? "" : "^@") && !git_run(tree, -1, (const char *const[]){"update-ref", ref, commit, NULL});
    free(base);
    if (!good) return false;
    if (bundle_write(tree, commit, file, without)) return true;
    (void)git_run(tree, -1, (const char *const[]){"update-ref", "-d", ref, NULL});
    return false;
}
/* The ref keeps the older commits that a part builds on, even when every branch
 * is rewritten and git collects garbage. Where that is not safe or not
 * possible, the file holds the whole history. */
bool archive_bundle(const char *tree, const char *commit, const char *other, const char *file, const char *ref) {
    return (!history_borrowed(tree) && bundle_part(tree, commit, other, file, ref)) || bundle_write(tree, commit, file, NULL);
}
static bool archive_fill(const struct archive *archive, const char *commit, const char *tree) {
    char before[COMMIT], file[F_PATH], ref[128];
    return commit_of(tree, "HEAD", before) && !f_path(file, sizeof(file), archive->directory, "pre-operation.bundle") && !f_format(ref, sizeof(ref), "refs/hydra/archive/%s", archive->run) &&
        f_record_put(archive->directory, "run-id", archive->run) && f_record_put(archive->directory, "pre-head", before) && f_record_put(archive->directory, "source", commit) &&
        f_record_put_number(archive->directory, "created-at", (int64_t)time(NULL)) && archive_bundle(tree, before, commit, file, ref);
}
bool archive_make(struct archive *archive, const struct subject *subject, const char *kind, const char *commit, const char *tree) {
    bool made = f_id_new("run_", kind, archive->run) && !f_format(archive->directory, F_PATH, "%s/archives/%s/%s", subject->head.directory, kind, archive->run) && !f_mkdirs(archive->directory) && archive_fill(archive, commit, tree);
    return made || f_say_no(&subject->by, "archive_failed", "check the free space and permissions of HYDRA_HOME, and git fsck", "the commit before the merge could not be kept; nothing was changed");
}
