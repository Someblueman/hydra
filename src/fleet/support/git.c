#define _XOPEN_SOURCE 700
#include "fleet/support/git.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define GIT_WORDS 40
static void take_own(const struct git_own *own) {
    if (setenv("GIT_INDEX_FILE", own->index, 1) || setenv("GIT_OBJECT_DIRECTORY", own->objects, 1) || setenv("GIT_ALTERNATE_OBJECT_DIRECTORIES", own->others, 1)) _exit(127);
}
static void run_git(const char *tree, const struct git_own *own, int out, int errors, const char *const args[]) {
    static const char *const elsewhere[] = {"GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_OBJECT_DIRECTORY", "GIT_COMMON_DIR"};
    char *argv[GIT_WORDS] = {(char *)"git", (char *)"-C", (char *)tree}; int null = open("/dev/null", O_RDWR); size_t count = 0, first = tree ? 3 : 1;
    for (; args[count] && count + 4 < GIT_WORDS; count++) argv[count + first] = (char *)args[count];
    for (size_t i = 0; i < sizeof(elsewhere) / sizeof(*elsewhere); i++) (void)unsetenv(elsewhere[i]);
    if (own) take_own(own);
    if (args[count] || null < 0 || dup2(null, STDIN_FILENO) < 0 || dup2(errors < 0 ? null : errors, STDERR_FILENO) < 0 || dup2(out < 0 ? null : out, STDOUT_FILENO) < 0) _exit(127);
    execvp(argv[0], argv);
    _exit(127);
}
bool git_open(struct git *git, const char *tree, int errors, const char *const args[]) { return git_open_own(git, tree, NULL, errors, args); }
bool git_open_own(struct git *git, const char *tree, const struct git_own *own, int errors, const char *const args[]) {
    int ends[2];
    *git = (struct git){.pid = -1};
    if (pipe(ends)) return false;
    (void)fcntl(ends[0], F_SETFD, FD_CLOEXEC); (void)fcntl(ends[1], F_SETFD, FD_CLOEXEC);
    if ((git->out = fdopen(ends[0], "r")) && !(git->pid = fork())) run_git(tree, own, ends[1], errors, args);
    (void)close(ends[1]);
    if (git->pid > 0) return true;
    if (git->out) (void)fclose(git->out); else (void)close(ends[0]);
    git->out = NULL;
    return false;
}
static int ended(pid_t pid) {
    int status;
    while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) return 1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
int git_close(struct git *git) {
    char rest[4096]; bool whole;
    /* Git ends by itself, not by a pipe that nobody reads. */
    while (fread(rest, 1, sizeof(rest), git->out) == sizeof(rest)) {}
    whole = !ferror(git->out);
    (void)fclose(git->out);
    git->out = NULL;
    int status = ended(git->pid);
    return whole || status ? status : 1;
}
int git_run(const char *tree, int errors, const char *const args[]) {
    pid_t pid = fork();
    if (!pid) run_git(tree, NULL, -1, errors, args);
    return pid < 0 ? 1 : ended(pid);
}
int git_save(const char *tree, const char *file, int errors, const char *const args[]) {
    int out = open(file, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600), status; pid_t pid;
    if (out < 0) return -1;
    if (!(pid = fork())) run_git(tree, NULL, out, errors, args);
    status = pid < 0 ? -1 : ended(pid);
    return close(out) ? -1 : status;
}
char *git_answer(const char *tree, const char *const args[]) {
    struct git git; char *line = NULL; size_t size = 0; ssize_t length;
    if (!git_open(&git, tree, -1, args)) return NULL;
    length = getline(&line, &size, git.out);
    if (length > 0 && line[length - 1] == '\n') line[length - 1] = '\0';
    if (!git_close(&git) && length > 0) return line;
    free(line);
    return NULL;
}
