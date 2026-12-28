#define _XOPEN_SOURCE 700
#include "fleet/state/records.h"
#include "fleet/steps/steps.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define GIT_WORDS 40
static void run_git(const char *tree, int out, int errors, const char *const args[]) {
    static const char *const elsewhere[] = {"GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_OBJECT_DIRECTORY", "GIT_COMMON_DIR"};
    char *argv[GIT_WORDS] = {(char *)"git", (char *)"-C", (char *)tree}; int null = open("/dev/null", O_RDWR); size_t count = 0;
    for (; args[count] && count + 4 < GIT_WORDS; count++) argv[count + 3] = (char *)args[count];
    for (size_t i = 0; i < sizeof(elsewhere) / sizeof(*elsewhere); i++) (void)unsetenv(elsewhere[i]);
    if (args[count] || null < 0 || dup2(null, STDIN_FILENO) < 0 || dup2(errors < 0 ? null : errors, STDERR_FILENO) < 0 || dup2(out < 0 ? null : out, STDOUT_FILENO) < 0) _exit(127);
    execvp(argv[0], argv);
    _exit(127);
}
bool git_open(struct git *git, const char *tree, int errors, const char *const args[]) {
    int ends[2];
    *git = (struct git){.pid = -1};
    if (pipe(ends)) return false;
    (void)fcntl(ends[0], F_SETFD, FD_CLOEXEC); (void)fcntl(ends[1], F_SETFD, FD_CLOEXEC);
    if ((git->out = fdopen(ends[0], "r")) && !(git->pid = fork())) run_git(tree, ends[1], errors, args);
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
    if (!pid) run_git(tree, -1, errors, args);
    return pid < 0 ? 1 : ended(pid);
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
bool git_record_head(const char *tree, const char *directory, const char *name) {
    static const char *const head[] = {"rev-parse", "--verify", "HEAD", NULL};
    char *commit = git_answer(tree, head); bool saved = commit && f_record_put(directory, name, commit);
    free(commit);
    return saved;
}
static bool configured(const char *tree, const char *key) {
    const char *const args[] = {"config", key, NULL}; char *value = git_answer(tree, args); bool known = value && *value;
    free(value);
    return known;
}
void git_identity(const char *tree, const char *options[GIT_IDENTITY]) {
    /* An option that is not needed says what holds anyway. */
    options[0] = options[2] = "-c";
    options[1] = configured(tree, "user.name") ? "commit.gpgsign=false" : "user.name=Hydra";
    options[3] = configured(tree, "user.email") ? "commit.gpgsign=false" : "user.email=hydra@localhost";
}
