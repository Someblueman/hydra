#define _XOPEN_SOURCE 700
#include "fleet/claims/claims.h"
#include "fleet/support/git.h"
#include <stdlib.h>
#include <string.h>

bool subject_load(struct subject *subject, const char *branch) {
    subject->branch = branch;
    if (!f_head_of_branch(branch, &subject->head)) return f_say_no(&subject->by, "head_not_found", "inspect active heads with hydra list", "head not found: %s", branch);
    f_record_copy(subject->head.directory, "worktree", subject->worktree, sizeof(subject->worktree));
    f_record_copy(subject->head.directory, "base-ref", subject->base, sizeof(subject->base));
    return true;
}
bool subject_words(struct subject *subject, int argc, char **argv, const char *actions) {
    if (!argc || !*argv[0]) return f_say_no(&subject->by, "invalid_input", actions, "action is required");
    if (argc < 2 || !*argv[1] || !strncmp(argv[1], "--", 2)) return f_say_no(&subject->by, "invalid_input", actions, "head is required");
    return true;
}

static bool starts(const char *text, const char *with) { return !strncmp(text, with, strlen(with)); }
bool path_pattern(const char *text) {
    size_t length = strlen(text);
    return length && *text != '/' && !strpbrk(text, "\t\r\n") && strcmp(text, "..") && !starts(text, "../") && !strstr(text, "/../") && (length < 3 || strcmp(text + length - 3, "/.."));
}
bool plain_name(const char *text) {
    static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-";
    return *text && !strchr("._-", *text) && strspn(text, letters) == strlen(text);
}

bool names_add(struct f_names *names, const char *name) {
    /* Room grows at each power of two, so it needs no field. */
    if (!(names->count & (names->count - 1))) {
        char **more = realloc(names->names, (names->count ? names->count * 2 : 1) * sizeof(*more));
        if (!more) return false;
        names->names = more;
    }
    if (!(names->names[names->count] = strdup(name))) return false;
    names->count++;
    return true;
}
static int by_bytes(const void *left, const void *right) { return strcmp(*(char *const *)left, *(char *const *)right); }
void names_order(struct f_names *names) {
    size_t kept = 0;
    if (names->count) qsort(names->names, names->count, sizeof(*names->names), by_bytes);
    for (size_t i = 0; i < names->count; i++) {
        if (kept && !strcmp(names->names[kept - 1], names->names[i])) free(names->names[i]);
        else names->names[kept++] = names->names[i];
    }
    names->count = kept;
}
bool names_read(struct f_names *names, FILE *from) {
    char *name = NULL; size_t size = 0; bool good = true;
    while (good && getdelim(&name, &size, '\0', from) > 0) good = !*name || names_add(names, name);
    free(name);
    return good;
}
bool changed_files(struct f_names *files, const struct subject *subject) {
    const char *const changed[] = {"diff", "--name-only", "-z", subject->base, "--", NULL}, *const untracked[] = {"ls-files", "--others", "--exclude-standard", "-z", NULL};
    struct git git[2]; bool good;
    *files = (struct f_names){0};
    if (!*subject->worktree || !git_open(&git[0], subject->worktree, 2, changed)) return false;
    good = git_open(&git[1], subject->worktree, 2, untracked);
    if (good) good = names_read(files, git[0].out) && names_read(files, git[1].out) && !git_close(&git[1]);
    good = !git_close(&git[0]) && good;
    names_order(files);
    return good;
}
