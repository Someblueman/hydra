#define _XOPEN_SOURCE 700
#include "fleet/head/start.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/process.h"
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define NOT_ADMITTED 125
#define LOCK_SECONDS "HYDRA_ADMISSION_LOCK_SECONDS"

/* What a place is asked for with. */
struct request { char project[ADMISSION_TOKEN], labels[ADMISSION_LABELS]; };

/* --- a task's own numbers --- */

/* The checkout of a task that another computer sent has a file of one line,
 * "<task> <project> <seconds> <labels>". IDs start with the task, so that
 * cancelling it finds its places. */
static bool read_task(struct start *start, struct request *request, const char *line) {
    char task[ADMISSION_TOKEN], id[ADMISSION_TOKEN], rest; int end = 0;
    if (sscanf(line, "%160s %160s %15s %2048s%n%c", task, request->project, start->patience, request->labels, &end, &rest) != 4 || line[end]) return false;
    if (strncmp(task, "task_", 5) || !admission_token(task) || !admission_token(request->project) || admission_number(start->patience) < 0 || !admission_labels(request->labels)) return false;
    return !f_copy(id, sizeof(id), start->place) && !f_format(start->place, sizeof(start->place), "%s.%s", task, id);
}
static bool of_task(struct start *start, struct request *request) {
    static const char *const args[] = {"rev-parse", "--git-common-dir", NULL};
    char *common = git_answer(NULL, args), path[F_PATH], *text; struct stat info; bool known = common && !f_format(path, sizeof(path), "%s/hydra/admission-context", common);
    free(common);
    if (!known) return false;
    if (lstat(path, &info)) return true;
    if (!S_ISREG(info.st_mode) || !(text = f_read(path, 4096))) return false;
    known = *text && text[strlen(text) - 1] == '\n';
    if (known) { text[strlen(text) - 1] = '\0'; known = read_task(start, request, text); }
    free(text);
    return known;
}
static const char *set_or(const char *name, const char *usual) { const char *value = getenv(name); return value && *value ? value : usual; }
static bool prepare(struct start *start, struct request *request) {
    return !f_copy(request->project, sizeof(request->project), start->head.project) &&
        !f_copy(start->patience, sizeof(start->patience), set_or("HYDRA_ADMISSION_QUEUE_SECONDS", "60")) &&
        !f_copy(request->labels, sizeof(request->labels), set_or("HYDRA_ADMISSION_LABELS", "-")) && of_task(start, request);
}

/* --- waiting --- */

/* This wait for a busy lock lasts as long as the one for the place. The agent
 * must not inherit it. */
struct patience { char *before; };
static struct patience be_patient(const struct start *start) {
    const char *set = getenv(LOCK_SECONDS); struct patience kept = {set ? strdup(set) : NULL};
    (void)setenv(LOCK_SECONDS, start->patience, 1);
    return kept;
}
static void be_usual(struct patience kept) {
    if (kept.before) (void)setenv(LOCK_SECONDS, kept.before, 1); else (void)unsetenv(LOCK_SECONDS);
    free(kept.before);
}
static void on_stop(int signal_number) { f_stopped = signal_number; }
/* A stopped wait gives its request back; at other times a signal ends this
 * process, as it does any command. */
static int wait_for_it(const struct start *start, const struct request *request) {
    static const int signals[] = {SIGINT, SIGTERM, SIGHUP}; struct sigaction before[3], stop = {.sa_handler = on_stop}; int result;
    sigemptyset(&stop.sa_mask);
    for (size_t i = 0; i < 3; i++) { (void)sigaction(signals[i], NULL, &before[i]); if (before[i].sa_handler != SIG_IGN) (void)sigaction(signals[i], &stop, NULL); }
    result = admission_take(start->place, request->project, start->patience, request->labels);
    for (size_t i = 0; i < 3; i++) (void)sigaction(signals[i], &before[i], NULL);
    return result;
}
int place_take(struct start *start) {
    struct request request; struct patience kept; int result;
    if (!prepare(start, &request)) { fputs("Error: the admission settings of this checkout cannot be read\n", stderr); return NOT_ADMITTED; }
    kept = be_patient(start);
    result = wait_for_it(start, &request);
    be_usual(kept);
    return result;
}
void place_leave(const struct start *start) {
    struct patience kept = be_patient(start);
    (void)!admission_give_back(start->place, true);
    be_usual(kept);
}
void place_lose(const struct start *start) {
    struct patience kept = be_patient(start);
    (void)!admission_lose(start->place);
    be_usual(kept);
}
