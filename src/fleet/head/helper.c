#define _XOPEN_SOURCE 700
#include "fleet/head/helper.h"
#include "fleet/support/files.h"
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* bin/hydra finds hydra-fleet the same way: a checkout has them in build, an
 * installation in ../libexec/hydra. */
bool helper_find(const char *program, const char *variable, char path[F_PATH]) {
    static const char *const places[] = {"build", "libexec/hydra"}; const char *set = getenv(variable); char root[F_PATH], *name;
    if (set && *set) return !f_copy(path, F_PATH, set) && !access(path, X_OK);
    for (int up = 0; up < 2; up++) {
        if (!up && f_copy(root, sizeof(root), f_hydra)) return false;
        if (!(name = strrchr(root, '/')) || name == root) return false;
        *name = '\0';
    }
    for (size_t i = 0; i < sizeof(places) / sizeof(*places); i++) if (!f_format(path, F_PATH, "%s/%s/%s", root, places[i], program) && !access(path, X_OK)) return true;
    return false;
}
static int finished(pid_t pid) {
    int status = 0;
    if (pid < 0) return 127;
    while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) return 127;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
int helper_run(char *const argv[]) {
    pid_t pid;
    (void)fflush(stdout);
    if (!(pid = fork())) { execvp(argv[0], argv); _exit(127); }
    return finished(pid);
}
static char *all_of(FILE *file) {
    struct hydra_text text = {0}; char part[1024];
    rewind(file);
    while (fgets(part, sizeof(part), file)) hydra_text_add(&text, part);
    return hydra_text_take(&text);
}
/* Files and no pipes: neither side can wait for the other. */
int helper_choose(char *const argv[], const char *input, char **answer) {
    FILE *in = tmpfile(), *out = tmpfile(); int status = 127; pid_t pid;
    *answer = NULL;
    if (in && out && fputs(input, in) >= 0 && !fflush(in) && !fseek(in, 0, SEEK_SET)) {
        (void)fflush(stdout);
        if (!(pid = fork())) {
            if (dup2(fileno(in), STDIN_FILENO) >= 0 && dup2(fileno(out), STDOUT_FILENO) >= 0) execvp(argv[0], argv);
            _exit(127);
        }
        status = finished(pid);
        *answer = all_of(out);
    }
    if (in) (void)fclose(in);
    if (out) (void)fclose(out);
    return status;
}
bool usage_refused(const char *command, const char *format, ...) {
    va_list values; pid_t pid;
    fputs("Error: ", stderr);
    va_start(values, format); (void)vfprintf(stderr, format, values); va_end(values);
    fputc('\n', stderr); (void)fflush(stdout);
    if (!(pid = fork())) {
        if (dup2(STDERR_FILENO, STDOUT_FILENO) >= 0) execlp(f_hydra, f_hydra, command, "--help", (char *)NULL);
        _exit(127);
    }
    (void)finished(pid);
    return false;
}
