#define _XOPEN_SOURCE 700
#include "fleet/head/head.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

/* --- questions --- */

bool unattended(void) {
    const char *quiet = getenv("HYDRA_NONINTERACTIVE"), *ci = getenv("CI");
    return (quiet && *quiet) || (ci && *ci);
}
/* A line of standard input, byte by byte: what follows is for the next
 * question or for a command that is started. */
static void read_answer(char *answer, size_t size) {
    size_t used = 0; char byte; ssize_t got;
    while ((got = read(STDIN_FILENO, &byte, 1)) == 1 || (got < 0 && errno == EINTR)) {
        if (got < 0) continue;
        if (byte == '\n') break;
        if (used + 1 < size) answer[used++] = (char)tolower((unsigned char)byte);
    }
    answer[used] = '\0';
}
bool confirmed(const char *format, ...) {
    va_list values; char answer[8];
    va_start(values, format); (void)vprintf(format, values); va_end(values);
    fputs(" [y/N] ", stdout); (void)fflush(stdout);
    read_answer(answer, sizeof(answer));
    return !strcmp(answer, "y") || !strcmp(answer, "yes");
}

/* --- work that would be lost --- */

static void add_half_done(const char *tree, struct hydra_text *lines) {
    static const char *const args[] = {"rev-parse", "--absolute-git-dir", NULL};
    static const struct { const char *file, *what; } states[] = {
        {"rebase-merge", "rebase"}, {"rebase-apply", "rebase"}, {"MERGE_HEAD", "merge"}, {"CHERRY_PICK_HEAD", "cherry-pick"}, {"REVERT_HEAD", "revert"}};
    char *directory = git_answer(tree, args); size_t at = 0;
    while (directory && at < sizeof(states) / sizeof(*states) && !f_record_has(directory, states[at].file)) at++;
    if (directory && at < sizeof(states) / sizeof(*states)) hydra_text_format(lines, "a %s is in progress\n", states[at].what);
    free(directory);
}
static bool add_loose(const char *tree, struct hydra_text *lines) {
    static const char *const branch[] = {"symbolic-ref", "-q", "HEAD", NULL}, *const born[] = {"rev-parse", "-q", "--verify", "HEAD", NULL},
        *const count[] = {"rev-list", "--count", "HEAD", "--not", "--branches", "--tags", "--remotes", NULL};
    char *commits; bool known;
    if (!git_run(tree, -1, branch) || git_run(tree, -1, born)) return true;
    known = (commits = git_answer(tree, count)) != NULL;
    if (known && strcmp(commits, "0")) hydra_text_format(lines, "%s commit(s) are on no branch (detached HEAD)\n", commits);
    free(commits);
    return known;
}
static bool add_submodules(const char *tree, struct hydra_text *lines) {
    static const char *const each[] = {"submodule", "--quiet", "foreach", "--recursive",
        "n=\"$(git rev-list --count HEAD --branches --not --remotes 2>/dev/null || echo 0)\"\n"
        "[ \"$n\" -eq 0 ] || echo \"submodule $displaypath has $n commit(s) that are on no remote\"\n"
        "[ -z \"$(git status --porcelain --untracked-files=no 2>/dev/null)\" ] || echo \"submodule $displaypath has uncommitted files\"", NULL};
    struct git git; char *line = NULL; size_t size = 0;
    if (!git_open(&git, tree, -1, each)) return false;
    while (getline(&line, &size, git.out) > 0) hydra_text_add(lines, line);
    free(line);
    /* A submodule that is only half there ends the listing; it holds no work. */
    (void)git_close(&git);
    return true;
}
bool tree_unkept(const char *tree, struct hydra_text *lines) {
    static const char *const args[] = {"rev-parse", "--absolute-git-dir", NULL};
    char *directory = git_answer(tree, args); bool known = true, nested = directory && f_record_directory(directory, "modules");
    if (directory) {
        add_half_done(tree, lines);
        known = add_loose(tree, lines) && (!nested || add_submodules(tree, lines));
    }
    free(directory);
    return known;
}
static bool nothing_unkept(const char *tree) {
    struct hydra_text lines = {0}; bool known = tree_unkept(tree, &lines); char *text = hydra_text_take(&lines), *rest = NULL;
    bool nothing = known && text && !*text;
    if (!known || !text) fprintf(stderr, "Error: git could not tell whether removing %s would lose commits\n", tree);
    else if (*text) {
        fputs("Error: Removing the worktree would lose work that is on no branch or remote:\n", stderr);
        for (char *line = strtok_r(text, "\n", &rest); line; line = strtok_r(NULL, "\n", &rest)) fprintf(stderr, "  %s\n", line);
        fprintf(stderr, "Next: put it on a branch or push the submodule in %s, or finish or abort what is in progress\n", tree);
    }
    free(text);
    return nothing;
}
static bool untracked_given_up(const char *tree, enum tree_untracked untracked) {
    static const char *const others[] = {"ls-files", "--others", "--exclude-standard", "--", NULL};
    struct git git; bool any = git_open(&git, tree, STDERR_FILENO, others);
    if (any) { any = fgetc(git.out) != EOF; if (git_close(&git)) any = true; } else any = true;
    if (!any || untracked == TREE_ANSWERED) return true;
    if (untracked == TREE_PROTECT) { fputs("Error: Worktree has untracked files; commit, stash or remove them first\n", stderr); return false; }
    if (unattended()) { fputs("Warning: Worktree has untracked files (proceeding in non-interactive mode)\n", stderr); return true; }
    fputs("Warning: Worktree has untracked files\n", stderr);
    if (confirmed("Continue anyway?")) return true;
    fputs("Aborted\n", stderr);
    return false;
}
bool tree_removable(const char *tree, enum tree_untracked untracked) {
    static const char *const changed[] = {"diff", "--quiet", "--", NULL}, *const staged[] = {"diff", "--cached", "--quiet", "--", NULL};
    if (git_run(tree, -1, changed) || git_run(tree, -1, staged)) {
        fputs("Error: Worktree has uncommitted changes\nPlease commit or stash your changes first\n", stderr);
        return false;
    }
    return nothing_unkept(tree) && untracked_given_up(tree, untracked);
}

/* --- removal --- */

static const char *wrong_path(const char *path) {
    static const char *const system[] = {"/bin/", "/sbin/", "/usr/bin/", "/usr/sbin/", "/etc/", "/boot/", "/sys/", "/proc/"};
    char whole[F_PATH + 2];
    if (!strcmp(path, "/")) return "Path cannot be root '/'";
    for (const char *at = path; *at; at++) if (iscntrl((unsigned char)*at)) return "Path contains control characters";
    if (f_format(whole, sizeof(whole), "/%s/", path)) return "Path is too long";
    if (strstr(whole, "/../")) return "Path contains directory traversal '..'";
    if (strstr(whole, "/./")) return "Path contains self-reference '.'";
    for (size_t i = 0; i < sizeof(system) / sizeof(*system); i++) if (!strncmp(path, system[i], strlen(system[i]))) return "Path points to system directory";
    return NULL;
}
bool tree_remove(const char *tree) {
    const char *const args[] = {"worktree", "remove", "--force", "--", tree, NULL}, *wrong = wrong_path(tree);
    if (wrong) { fprintf(stderr, "Error: %s: %s\n", wrong, tree); return false; }
    (void)fflush(stdout);
    return !git_run(NULL, STDERR_FILENO, args);
}
int head_unkept_command(int argc, char **argv) {
    struct hydra_text lines = {0}; bool known = argc == 1 && tree_unkept(argv[0], &lines); char *text = hydra_text_take(&lines);
    if (known && text) fputs(text, stdout);
    known = known && text;
    free(text);
    return known ? 0 : 1;
}
