#define _XOPEN_SOURCE 700
#include "fleet/admission/admission.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/process.h"
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NOT_ADMITTED 125
#define LOCK_SECONDS "HYDRA_ADMISSION_LOCK_SECONDS"

/* --- a task's own numbers --- */

/* The checkout of a task that another computer sent has a file of one line,
 * "<task> <project> <seconds> <labels>". IDs start with the task, so that
 * cancelling it finds its places. */
static bool read_task(struct admission_owner *owner, const char *line) {
    char task[ADMISSION_TOKEN], id[ADMISSION_TOKEN], rest; int end = 0;
    if (sscanf(line, "%160s %160s %15s %2048s%n%c", task, owner->project, owner->patience, owner->labels, &end, &rest) != 4 || line[end]) return false;
    if (strncmp(task, "task_", 5) || !admission_token(task) || !admission_token(owner->project) || admission_number(owner->patience) < 0 || !admission_labels(owner->labels)) return false;
    return !f_copy(id, sizeof(id), owner->id) && !f_format(owner->id, sizeof(owner->id), "%s.%s", task, id) && admission_token(owner->id);
}
static bool of_task(struct admission_owner *owner) {
    static const char *const args[] = {"rev-parse", "--git-common-dir", NULL};
    char *common = git_answer(NULL, args), path[F_PATH], *text; struct stat info; bool known = common && !f_format(path, sizeof(path), "%s/hydra/admission-context", common);
    free(common);
    if (!known) return false;
    if (lstat(path, &info)) return true;
    if (!S_ISREG(info.st_mode) || !(text = f_read(path, 4096))) return false;
    known = *text && text[strlen(text) - 1] == '\n';
    if (known) { text[strlen(text) - 1] = '\0'; known = read_task(owner, text); }
    free(text);
    return known;
}
static const char *set_or(const char *name, const char *usual) { const char *value = getenv(name); return value && *value ? value : usual; }
bool admission_bind(struct admission_owner *owner, const char *id, const char *project) {
    return !f_copy(owner->id, sizeof(owner->id), id) && !f_copy(owner->project, sizeof(owner->project), project) &&
        !f_copy(owner->patience, sizeof(owner->patience), set_or("HYDRA_ADMISSION_QUEUE_SECONDS", "60")) &&
        !f_copy(owner->labels, sizeof(owner->labels), set_or("HYDRA_ADMISSION_LABELS", "-")) && of_task(owner);
}

/* --- waiting --- */

/* What runs with the place must not inherit the setting. */
struct patience { char *before; };
static struct patience be_patient(const struct admission_owner *owner) {
    const char *set = getenv(LOCK_SECONDS); struct patience kept = {set ? strdup(set) : NULL};
    (void)setenv(LOCK_SECONDS, owner->patience, 1);
    return kept;
}
static void be_usual(struct patience kept) {
    if (kept.before) (void)setenv(LOCK_SECONDS, kept.before, 1); else (void)unsetenv(LOCK_SECONDS);
    free(kept.before);
}
static void on_stop(int signal_number) { f_stopped = signal_number; }
typedef int (*wait_fn)(const struct admission_owner *owner);
/* A stopped wait gives its request back; at other times a signal does what it
 * did before. */
static int patiently(const struct admission_owner *owner, wait_fn wait) {
    static const int signals[] = {SIGINT, SIGTERM, SIGHUP}; struct sigaction before[3], stop = {.sa_handler = on_stop}; struct patience kept = be_patient(owner); int result;
    sigemptyset(&stop.sa_mask);
    for (size_t i = 0; i < 3; i++) { (void)sigaction(signals[i], NULL, &before[i]); if (before[i].sa_handler != SIG_IGN) (void)sigaction(signals[i], &stop, NULL); }
    result = wait(owner);
    for (size_t i = 0; i < 3; i++) (void)sigaction(signals[i], &before[i], NULL);
    be_usual(kept);
    return result;
}
static int take(const struct admission_owner *owner) { return admission_take(owner->id, owner->project, owner->patience, owner->labels); }
int admission_owner_take(struct admission_owner *owner, const char *id, const char *project) {
    if (admission_bind(owner, id, project)) return patiently(owner, take);
    fputs("Error: the admission settings of this checkout cannot be read\n", stderr);
    return NOT_ADMITTED;
}
void admission_owner_leave(const struct admission_owner *owner) {
    struct patience kept = be_patient(owner);
    (void)!admission_give_back(owner->id, true);
    be_usual(kept);
}
void admission_owner_lose(const struct admission_owner *owner) {
    struct patience kept = be_patient(owner);
    (void)!admission_lose(owner->id);
    be_usual(kept);
}

/* --- the same with a record of the answer --- */

/* The answers of hydra admission go to standard output, so that is the file
 * for as long as the command runs. */
static int answer_into(const char *file, int argc, char **argv) {
    int out = open(file, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600), usual, result = NOT_ADMITTED;
    (void)fflush(stdout);
    if (out < 0) return result;
    if ((usual = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3)) >= 0 && dup2(out, STDOUT_FILENO) >= 0) result = admission_command(argc, argv);
    (void)fflush(stdout);
    if (usual >= 0) { (void)dup2(usual, STDOUT_FILENO); (void)close(usual); }
    (void)close(out);
    return result;
}
static const char *answer_file;
static int take_recorded(const struct admission_owner *owner) {
    char *argv[] = {(char *)"wait", (char *)owner->id, (char *)owner->project, (char *)owner->patience, (char *)owner->labels};
    return answer_into(answer_file, 5, argv);
}
int admission_owner_take_recorded(const struct admission_owner *owner, const char *file) {
    answer_file = file;
    return patiently(owner, take_recorded);
}
void admission_owner_end_recorded(const struct admission_owner *owner, bool ended, const char *file) {
    char *argv[] = {(char *)(ended ? "release" : "unknown"), (char *)owner->id, (char *)"--confirmed"}; struct patience kept = be_patient(owner);
    (void)answer_into(file, ended ? 3 : 2, argv);
    be_usual(kept);
}
