#define _XOPEN_SOURCE 700
#include "fleet/definition/definition.h"
#include "fleet/state/heads.h"
#include "fleet/state/trust.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char *repository(void) {
    char *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"--show-toplevel", NULL}, *root = f_answer_line(argv);
    if (root && *root) return root;
    free(root);
    return NULL;
}
bool definition_directory(const struct f_caller *caller, char directory[F_PATH]) {
    char *root = repository(); bool found = root && !f_path(directory, F_PATH, root, ".hydra/workflows");
    free(root);
    return found || f_say_no(caller, "not_in_repository", "pass an explicit workflow path", "workflow IDs require a Git repository");
}
bool definition_regular(const char *path) { struct stat info; return !stat(path, &info) && S_ISREG(info.st_mode); }
static bool ends_in(const char *text, const char *end) { size_t length = strlen(text), size = strlen(end); return length >= size && !strcmp(text + length - size, end); }
static bool by_id(const struct f_caller *caller, const char *id, char file[F_PATH]) {
    char directory[F_PATH];
    if (!f_record_name(id)) return f_say_no(caller, "invalid_reference", "use lowercase letters, digits, single hyphens or underscores", "invalid workflow ID '%s'", id);
    if (!definition_directory(caller, directory)) return false;
    return (!f_format(file, F_PATH, "%s/%s.yml", directory, id) && definition_regular(file)) || !f_format(file, F_PATH, "%s/%s.yaml", directory, id);
}

/* The working directory as the user names it, links included. */
static bool working_directory(char out[F_PATH]) {
    const char *named = getenv("PWD"); struct stat here, there;
    if (named && *named == '/' && !stat(".", &here) && !stat(named, &there) && here.st_dev == there.st_dev && here.st_ino == there.st_ino) return !f_copy(out, F_PATH, named);
    return getcwd(out, F_PATH) != NULL;
}
/* Appends the parts of path to whole, without "." and with ".." taken back. */
static bool append_parts(char whole[F_PATH], const char *path) {
    size_t used = strlen(whole);
    while (used && whole[used - 1] == '/') whole[--used] = '\0';
    for (path += strspn(path, "/"); *path; path += strspn(path, "/")) {
        size_t length = strcspn(path, "/");
        if (length == 2 && !strncmp(path, "..", 2)) { while (used && whole[used - 1] != '/') used--; whole[used -= used > 0] = '\0'; }
        else if (length != 1 || *path != '.') {
            if (used + length + 2 > F_PATH) return false;
            whole[used++] = '/'; memcpy(whole + used, path, length); whole[used += length] = '\0';
        }
        path += length;
    }
    return true;
}
bool definition_find(const struct f_caller *caller, const char *reference, char file[F_PATH]) {
    char named[F_PATH] = "", whole[F_PATH] = "";
    if (strchr(reference, '/') || ends_in(reference, ".yml") || ends_in(reference, ".yaml")) {
        if (f_copy(named, sizeof(named), reference)) *named = '\0';
    } else if (!by_id(caller, reference, named)) return false;
    if (!definition_regular(named)) return f_say_no(caller, "definition_not_found", "pass a file path or add .hydra/workflows/<id>.yml", "workflow definition not found: %s", *named ? named : reference);
    return ((*named == '/' || working_directory(whole)) && append_parts(whole, named) && !f_copy(file, F_PATH, whole)) ||
        f_say_no(caller, "definition_not_found", "use a shorter path", "the path of the workflow definition cannot be told: %s", named);
}

static bool inside(const char *file, const char *root) {
    size_t length = strlen(root);
    return !strncmp(file, root, length) && !strncmp(file + length, "/.hydra/", 8);
}
bool definition_trusted(const struct f_caller *caller, const char *file) {
    char *root = repository(), *real = realpath(file, NULL); bool trusted;
    /* git names the repository without links, the user perhaps with some. */
    trusted = !root || (!inside(file, root) && !(real && inside(real, root))) || f_project_trusted(root);
    free(root); free(real);
    return trusted || f_say_no(caller, "trust_required", "review .hydra and run hydra init --trust", "repository workflow is not trusted or changed: %s", file);
}
