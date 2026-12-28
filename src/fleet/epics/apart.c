#define _XOPEN_SOURCE 700
#include "fleet/epics/epics.h"
#include "fleet/launch/launch.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/locale.h"
#include "fleet/support/process.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define PROBLEM_LIMIT 900U

void epic_own_environment(void) {
    static const char *const names[] = {"HYDRA_HEAD_ID", "HYDRA_INSTANCE_ID", "HYDRA_WORKFLOW_STEP", "HYDRA_PLAN_ALLOW_AGENT", "HYDRA_EPIC_PART", "HYDRA_PLAN_HOST"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) (void)unsetenv(names[i]);
}
void epic_detached(const struct f_caller *by, const char *const words[]) {
    char root[F_PATH], *argv[8] = {(char *)f_hydra}; int input;
    for (size_t i = 0; words[i] && i + 2 < sizeof(argv) / sizeof(argv[0]); i++) argv[i + 1] = (char *)words[i];
    if (!epic_checkout(by, root) || (input = open("/dev/null", O_RDONLY)) < 0) return;
    (void)fflush(NULL);
    epic_own_environment();
    (void)f_detach(root, input, argv);
    close(input);
}

/* --- a child with a log --- */

static bool to_log(const char *log) {
    int null = open("/dev/null", O_RDONLY), out = open(log, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0600);
    bool done = null >= 0 && out >= 0 && dup2(null, STDIN_FILENO) >= 0 && dup2(out, STDOUT_FILENO) >= 0 && dup2(out, STDERR_FILENO) >= 0;
    if (null > STDERR_FILENO) close(null);
    if (out > STDERR_FILENO) close(out);
    return done;
}
/* What is started gets the signals and the locale that the user has. */
static bool as_the_user(void) {
    static const int numbers[] = {SIGINT, SIGTERM, SIGHUP, SIGPIPE};
    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) (void)signal(numbers[i], SIG_DFL);
    return f_locale_back();
}
int epic_apart(const char *log, int (*work)(void *context), void *context) {
    int status = 1; pid_t child;
    (void)fflush(NULL);
    if ((child = fork()) < 0) return 1;
    if (!child) {
        if (to_log(log) && as_the_user()) status = work(context);
        (void)fflush(NULL);
        _exit(status);
    }
    while (waitpid(child, &status, 0) < 0) if (errno != EINTR) return 1;
    return f_exit_code(status);
}
char *epic_error_text(const char *log) {
    struct hydra_text said = {0}; FILE *file = fopen(log, "re"); char *line = NULL, *last = NULL, *error = NULL, *next = NULL, *text; size_t size = 0; ssize_t length;
    while (file && (length = getline(&line, &size, file)) > 0) {
        if (line[length - 1] == '\n') line[length - 1] = '\0';
        if (!strncmp(line, "Error: ", 7)) { free(error); free(next); error = strdup(line + 7); next = NULL; }
        else if (!strncmp(line, "Next: ", 6)) { free(next); next = strdup(line + 6); }
        if (strspn(line, " \t\r") != strlen(line)) { free(last); last = strdup(line); }
    }
    if (file) (void)fclose(file);
    hydra_text_add(&said, error ? error : last ? last : "it said nothing");
    if (error && next) hydra_text_format(&said, "; %s", next);
    text = hydra_text_take(&said);
    free(line); free(last); free(error); free(next);
    return text;
}
int epic_spawn(void *context) {
    const struct epic_spawn *spawn = context; char *argv[9] = {(char *)f_hydra, (char *)"spawn", (char *)spawn->branch}; size_t at = 3;
    if (*spawn->profile) { argv[at++] = (char *)"--profile"; argv[at++] = (char *)spawn->profile; }
    if (spawn->prompt_file) { argv[at++] = (char *)"--prompt-file"; argv[at++] = (char *)spawn->prompt_file; }
    if (spawn->prompt) { argv[at++] = (char *)"--prompt"; argv[at++] = (char *)spawn->prompt; }
    if (spawn->headless) argv[at++] = (char *)"--headless";
    if (spawn->directory && chdir(spawn->directory)) return 1;
    /* The user stays where they are, and nobody answers a question. */
    if (!spawn->prompt && (setenv("HYDRA_NO_SWITCH", "1", 1) || (!spawn->headless && setenv("HYDRA_NONINTERACTIVE", "1", 1)))) return 1;
    (void)fflush(NULL);
    if (!as_the_user()) return 1;
    execvp(argv[0], argv);
    return 127;
}

/* --- what went wrong --- */

char *epic_diagnostics(json_object *answer) {
    char *text = NULL; size_t size = 0, length; FILE *out = open_memstream(&text, &size);
    if (!out) return NULL;
    plan_diagnostics_print(answer, out);
    if (fclose(out)) { free(text); return NULL; }
    for (length = strlen(text); length && text[length - 1] == '\n'; length--) text[length - 1] = '\0';
    for (char *at = text; *at; at++) if (strchr("\n\t\r", *at)) *at = ' ';
    return text;
}
void epic_problem(const char *own, const char *format, ...) {
    struct hydra_text words = {0}; va_list values; char *text; size_t length;
    va_start(values, format); hydra_text_values(&words, format, values); va_end(values);
    text = hydra_text_take(&words);
    /* What Ctrl-C cut off is no problem of the part. */
    if (!text || f_stopped) { free(text); return; }
    for (char *at = text; *at; at++) if (strchr("\n\t\r", *at)) *at = ' ';
    if ((length = strlen(text)) > PROBLEM_LIMIT) {
        for (length = PROBLEM_LIMIT; length && ((unsigned char)text[length] & 0xC0U) == 0x80U; length--) {}
        text[length] = '\0';
    }
    if (!f_record_put(own, "problem", text)) fprintf(stderr, "Warning: this could not be saved: %s\n", text);
    free(text);
}
