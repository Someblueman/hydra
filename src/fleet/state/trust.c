#include "fleet/state/trust.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/workflow/workflow_bindings.h"
#include "fleet/workflow/workflow_drive.h"
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define DEPTH 64

/* The files of a directory by path. Links and anything else that is not a
 * file or a directory make it untrusted, as do names of several lines. */
struct files { char **paths; size_t count, room; };
static bool add(struct files *files, const char *path) {
    if (wdr_grow((void **)&files->paths, &files->room, files->count, sizeof(*files->paths)) || !(files->paths[files->count] = strdup(path))) return false;
    files->count++;
    return true;
}
static bool collect(struct files *files, const char *directory, const char *excluded, int depth);
static bool collect_one(struct files *files, const char *path, const char *excluded, int depth) {
    struct stat info;
    if (!strcmp(path, excluded)) return true;
    if (strpbrk(path, "\r\n") || lstat(path, &info)) return false;
    return S_ISREG(info.st_mode) ? add(files, path) : S_ISDIR(info.st_mode) && collect(files, path, excluded, depth + 1);
}
static bool collect(struct files *files, const char *directory, const char *excluded, int depth) {
    char path[F_PATH]; struct dirent *entry; bool good = true; DIR *entries = depth < DEPTH ? opendir(directory) : NULL;
    if (!entries) return false;
    while (good && (entry = readdir(entries)))
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) good = !f_path(path, sizeof(path), directory, entry->d_name) && collect_one(files, path, excluded, depth);
    (void)closedir(entries);
    return good;
}
static int by_path(const void *left, const void *right) { return strcmp(*(char *const *)left, *(char *const *)right); }
/* "<path in directory> <digest>" for each file. */
static char *manifest(const struct files *files, size_t skip) {
    char (*digests)[WB_DIGEST] = calloc(files->count + 1, sizeof(*digests)); struct hydra_text text = {0};
    text.failed = !digests || !wb_digests(files->paths, files->count, false, digests);
    for (size_t i = 0; digests && i < files->count; i++) hydra_text_format(&text, "%s %s\n", files->paths[i] + skip, digests[i]);
    free(digests);
    return hydra_text_take(&text);
}
static bool config_digest(const char *directory, char digest[WB_DIGEST]) {
    struct files files = {0}; char excluded[F_PATH], *text = NULL; bool good;
    good = !f_path(excluded, sizeof(excluded), directory, "local.yml") && collect(&files, directory, excluded, 0);
    if (good && files.count) {
        qsort(files.paths, files.count, sizeof(*files.paths), by_path);
        text = manifest(&files, strlen(directory) + 1); good = text && wb_text_digest(text, digest);
    } else good = good && !f_copy(digest, WB_DIGEST, "none");
    for (size_t i = 0; i < files.count; i++) free(files.paths[i]);
    free(files.paths); free(text);
    return good;
}
bool f_project_digest(const char *root, char digest[F_CONFIG_DIGEST]) {
    char directory[F_PATH], found[WB_DIGEST]; struct stat info;
    if (f_path(directory, sizeof(directory), root, ".hydra")) return false;
    if (lstat(directory, &info)) return !f_copy(digest, F_CONFIG_DIGEST, "none");
    return S_ISDIR(info.st_mode) && config_digest(directory, found) && !f_copy(digest, F_CONFIG_DIGEST, found);
}
bool f_project_trusted(const char *root) {
    char digest[F_CONFIG_DIGEST]; bool trusted;
    char *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"--git-common-dir", NULL}, *common = f_answer_path(argv), *recorded;
    if (!common) return false;
    recorded = f_record_text(common, "hydra/trusted-config-hash");
    trusted = recorded && *recorded && f_project_digest(root, digest) && !strcmp(recorded, digest);
    free(common); free(recorded);
    return trusted;
}
bool f_settings_trusted(const char *root) {
    size_t length = strlen(f_home);
    return (!strncmp(root, f_home, length) && root[length] == '/') || f_project_trusted(root);
}
