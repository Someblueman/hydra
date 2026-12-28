#define _XOPEN_SOURCE 700
#include "fleet/admission/admission.h"
#include "fleet/events/events.h"
#include "fleet/exec/exec.h"
#include "fleet/state/records.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "fleet/workflow/workflow_drive.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define NOT_ADMITTED 125
#define TIMED_OUT 124
#define CANCELLED 143
#define GRACE_MS 1000
#define TIMED_OUT_MARK ".timed-out" /* agent_run.c looks for it */

/* One output: what is read from the command is in the file at once, up to
 * a limit; the rest is read too, so that the command is not held up. */
struct stream { int from, file; int64_t room; };
/* A command runs; it is told to stop when its time is over, ended a moment
 * later, and then its output is left when something else still holds it. */
enum stage { RUNNING, TOLD, ENDED, LEFT };
struct work {
    const struct exec_run *run; const struct exec_head *head;
    char record[F_PATH];
    struct admission_owner place;
    mode_t umask;                    /* the user's, for the command */
    pid_t pid; bool ended; int status;
    struct stream streams[2];
    enum stage stage; long limit;    /* when the stage is over; 0 for never */
    bool timed_out, told;
};

/* --- cancelling an agent --- */

/* Without an agent, a signal ends this process at once. */
static volatile sig_atomic_t cancelled;
static int wake[2] = {-1, -1};
static void on_cancel(int signal_number) {
    int error = errno;
    (void)signal_number;
    cancelled = 1;
    (void)!write(wake[1], "", 1);
    errno = error;
}
static bool listen_for_cancel(void) {
    struct sigaction action = {.sa_handler = on_cancel};
    sigemptyset(&action.sa_mask);
    if (pipe(wake)) return false;
    for (size_t i = 0; i < 2; i++) { (void)fcntl(wake[i], F_SETFD, FD_CLOEXEC); (void)fcntl(wake[i], F_SETFL, O_NONBLOCK); }
    return !sigaction(SIGTERM, &action, NULL) && !sigaction(SIGHUP, &action, NULL);
}

/* --- the record --- */

static bool in_record(const struct work *w, const char *name, char path[F_PATH]) { return !f_path(path, F_PATH, w->record, name); }
static int record_open(const struct work *w, const char *name) {
    char path[F_PATH];
    return in_record(w, name, path) ? open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600) : -1;
}
static void mark(const struct work *w, const char *name) {
    int file = record_open(w, name);
    if (file >= 0) (void)close(file);
}
/* The words, each with a NUL after it, as git hashes them. */
static bool words_digest(char *const argv[], char digest[72]) {
    char *hash[] = {(char *)"git", (char *)"hash-object", (char *)"--stdin", NULL}, *words, *at; size_t size = 0; struct f_capture cap = {0}; bool done;
    for (char *const *word = argv; *word; word++) size += strlen(*word) + 1;
    if (!(at = words = malloc(size))) return false;
    for (char *const *word = argv; *word; word++) { memcpy(at, *word, strlen(*word) + 1); at += strlen(*word) + 1; }
    done = !f_run(hash, words, size, 30, &cap) && !cap.status && cap.out && *cap.out;
    if (done) { cap.out[strcspn(cap.out, "\n")] = '\0'; done = !f_copy(digest, 72, cap.out); }
    f_capture_free(&cap); free(words);
    return done;
}
/* complete comes last: with it the rest is there. */
static void record_end(const struct work *w, int status) {
    char digest[72];
    if (f_record_put_number(w->record, "status", status) && f_record_put(w->record, "branch", w->head->branch) &&
        f_record_put_number(w->record, "finished-at", (int64_t)time(NULL)) && words_digest(w->run->argv, digest) && f_record_put(w->record, "argv-hash", digest)) mark(w, "complete");
    else fprintf(stderr, "Error: the record of the command in '%s' could not be completed\n", w->head->branch);
}
/* A command that never ran. */
static void record_refused(const struct work *w, int status, const char *why) {
    int file = record_open(w, "stderr");
    mark(w, "stdout");
    if (file >= 0) { (void)!f_write_all(file, why, strlen(why)); (void)close(file); }
    (void)!f_record_put_number(w->record, "status", status);
}

/* --- the command --- */

static void become_command(const struct work *w, const int outputs[2]) {
    int none = open("/dev/null", O_RDONLY); int error;
    (void)signal(SIGTERM, SIG_DFL); (void)signal(SIGHUP, SIG_DFL);
    if (none < 0 || dup2(none, STDIN_FILENO) < 0 || dup2(outputs[0], STDOUT_FILENO) < 0 || dup2(outputs[1], STDERR_FILENO) < 0) _exit(126);
    (void)umask(w->umask);
    if (chdir(w->head->worktree) || setenv("PWD", w->head->worktree, 1)) { fprintf(stderr, "hydra exec: %s: %s\n", w->head->worktree, strerror(errno)); _exit(1); }
    execvp(w->run->argv[0], w->run->argv);
    error = errno;
    fprintf(stderr, "hydra exec: %s: %s\n", w->run->argv[0], strerror(error));
    (void)fflush(stderr);
    _exit(error == ENOENT ? 127 : 126);
}
static bool pipes_open(int ends[2][2]) {
    if (pipe(ends[0])) return false;
    if (pipe(ends[1])) { (void)close(ends[0][0]); (void)close(ends[0][1]); return false; }
    for (size_t i = 0; i < 4; i++) (void)fcntl(ends[i / 2][i % 2], F_SETFD, FD_CLOEXEC);
    return true;
}
static bool begin(struct work *w) {
    static const char *const names[] = {"stdout", "stderr"}; int ends[2][2], outputs[2];
    if (!pipes_open(ends)) return false;
    for (size_t i = 0; i < 2; i++) { outputs[i] = ends[i][1]; w->streams[i] = (struct stream){.from = ends[i][0], .file = record_open(w, names[i]), .room = w->run->most}; }
    /* Already now: this is how a running step's output is found. */
    if (w->streams[0].file >= 0 && w->streams[1].file >= 0 && f_record_put_number(w->record, "started-at", (int64_t)time(NULL)) && !(w->pid = fork())) become_command(w, outputs);
    (void)close(outputs[0]); (void)close(outputs[1]);
    w->limit = w->run->timeout ? f_milliseconds() + (long)w->run->timeout * 1000 : 0;
    return w->pid > 0;
}

/* --- its output and its end --- */

static void stream_close(struct stream *stream) {
    if (stream->from >= 0) (void)close(stream->from);
    if (stream->file >= 0) (void)close(stream->file);
    stream->from = stream->file = -1;
}
static void stream_read(struct stream *stream) {
    char bytes[65536]; ssize_t count = read(stream->from, bytes, sizeof(bytes)); size_t kept;
    if (count < 0 && errno == EINTR) return;
    if (count <= 0) { stream_close(stream); return; }
    kept = (int64_t)count < stream->room ? (size_t)count : (size_t)stream->room;
    stream->room -= (int64_t)kept;
    if (kept && f_write_all(stream->file, bytes, kept)) { perror("Error: the output of the command cannot be written"); stream->room = 0; }
}
static bool reading(const struct work *w) { return w->streams[0].from >= 0 || w->streams[1].from >= 0; }
static bool finished(const struct work *w) { return w->ended && !reading(w); }
static void look(struct work *w, int options) {
    int status; pid_t pid;
    if (w->ended) return;
    while ((pid = waitpid(w->pid, &status, options)) < 0 && errno == EINTR) {}
    if (!pid) return;
    w->ended = true;
    w->status = pid > 0 ? f_exit_code(status) : 1;
}
/* What looks after an agent ends the agent's own processes. */
static void tell(const struct work *w) { if (w->run->agent) (void)kill(w->pid, SIGTERM); else wdr_signal_tree(w->pid, SIGTERM); }
/* The time of a stage is over. Whatever still holds the output then is not a
 * child of this process, so nobody can say that it ended. */
static void next_stage(struct work *w) {
    w->stage = w->stage == TOLD && w->ended ? LEFT : (enum stage)(w->stage + 1);
    if (w->stage == TOLD) { w->timed_out = true; mark(w, TIMED_OUT_MARK); if (!w->ended) tell(w); }
    if (w->stage == ENDED && !w->ended) wdr_signal_tree(w->pid, SIGKILL);
    /* From now: finding all its processes can take longer than this on a busy
     * computer, and its end has not been looked at since. */
    w->limit = w->stage == LEFT ? 0 : f_milliseconds() + GRACE_MS;
    if (w->stage != LEFT) return;
    mark(w, "output-incomplete");
    stream_close(&w->streams[0]); stream_close(&w->streams[1]);
    look(w, 0);
}
/* Waits for output, a signal, the end of the stage or, once there is no more
 * output, a little while. */
static void wait_for_more(struct work *w, long *pause) {
    struct pollfd fds[3] = {{.fd = wake[0], .events = POLLIN}, {.fd = w->streams[0].from, .events = POLLIN}, {.fd = w->streams[1].from, .events = POLLIN}};
    long left = w->limit ? w->limit - f_milliseconds() : -1; char bytes[16];
    if (!reading(w)) { *pause = f_reap_pause_us(*pause); if (left < 0 || left > *pause / 1000 + 1) left = *pause / 1000 + 1; }
    if (w->limit && left < 0) left = 0;
    if (poll(fds, 3, left > 60000 ? 60000 : (int)left) <= 0) return;
    if (fds[0].revents) (void)!read(wake[0], bytes, sizeof(bytes));
    for (size_t i = 0; i < 2; i++) if (fds[i + 1].revents) stream_read(&w->streams[i]);
}
static void see_through(struct work *w) {
    long pause = 0;
    for (look(w, WNOHANG); !finished(w); look(w, WNOHANG)) {
        if (cancelled && !w->told && !w->ended) { w->told = true; (void)kill(w->pid, SIGTERM); }
        if (w->limit && f_milliseconds() >= w->limit) next_stage(w);
        else wait_for_more(w, &pause);
    }
}

/* --- all of it --- */

static void release(const struct work *w, bool ended) {
    char path[F_PATH];
    if (in_record(w, ended ? "admission-release.json" : "admission-unknown.json", path)) admission_owner_end_recorded(&w->place, ended, path);
    if (!ended) fprintf(stderr, "Error: exec output did not finish before the deadline; descendant termination is unconfirmed and admission remains held (%s)\n", w->place.id);
}
/* The head may have been removed meanwhile; its log is not made again. */
static void tell_head(const struct work *w, int status) {
    struct event_stream stream; char payload[128]; const struct event_new event = {.instance = w->head->instance, .type = "exec.completed", .actor_kind = "hydra", .actor = "local", .payload = payload, .extra = ""};
    if (f_record_has(w->head->head.directory, "current-instance") && event_stream_of(&stream, w->run->project, w->head->head.id) &&
        !f_format(payload, sizeof(payload), "{\"run_id\":\"%s\",\"exit_code\":%d}", w->run->id, status)) (void)!event_record(&stream, &event, NULL);
}
static void run_it(struct work *w) {
    char path[F_PATH]; int status;
    if (!begin(w)) {
        stream_close(&w->streams[0]); stream_close(&w->streams[1]);
        record_refused(w, 1, "Hydra could not start the command\n");
        release(w, true);
        return;
    }
    see_through(w);
    status = w->timed_out ? TIMED_OUT : w->told ? CANCELLED : w->status;
    record_end(w, status);
    /* That the command ended and that its place is free are two facts. */
    release(w, w->stage != LEFT);
    if (in_record(w, TIMED_OUT_MARK, path)) (void)unlink(path);
    tell_head(w, status);
}
/* The answer says why there is no place. */
static void not_admitted(const struct work *w, const char *answer) {
    char *why = f_read(answer, 65536);
    record_refused(w, NOT_ADMITTED, why ? why : "Hydra could not ask for a place on this computer\n");
    free(why);
}
void exec_look_after(const struct exec_run *run, const struct exec_head *head) {
    struct work w = {.run = run, .head = head, .umask = umask(077), .streams = {{.from = -1, .file = -1}, {.from = -1, .file = -1}}}; char id[ADMISSION_TOKEN], answer[F_PATH]; int refused;
    if (f_path(w.record, sizeof(w.record), run->directory, head->head.id) || f_mkdirs(w.record) || f_format(id, sizeof(id), "%s-%s", run->id, head->head.id) ||
        !in_record(&w, "admission.json", answer) || (run->agent && !listen_for_cancel())) { fprintf(stderr, "Error: the record of the command in '%s' cannot be written\n", head->branch); return; }
    if (!admission_bind(&w.place, id, run->project)) { record_refused(&w, NOT_ADMITTED, "Invalid admission binding\n"); return; }
    refused = admission_owner_take_recorded(&w.place, answer);
    if (refused == NOT_ADMITTED) not_admitted(&w, answer);
    else if (!refused) run_it(&w);
}
