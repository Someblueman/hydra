#include "fleet/support/parallel.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* How soon a stop request is noticed. Results never wait for this. */
#define STOP_CHECK_MS 20
#define READ_SIZE 65536U

/* A process and what it has sent so far. pid is 0 in a free slot. The write
 * end of its pipe is closed on exec, so an ssh it leaves behind does not hold
 * the pipe open, and the end of the output is the end of the process. */
struct worker { pid_t pid; int from; size_t item, size; char *text; };
struct pool { struct worker workers[F_PARALLEL]; unsigned slots, running; size_t limit; json_object *results; };

static void send_result(int to, json_object *result) {
    const char *text = result ? json_object_to_json_string_ext(result, JSON_C_TO_STRING_PLAIN) : "";
    size_t left = strlen(text);
    while (left) {
        ssize_t sent = write(to, text, left);
        if (sent < 0 && errno == EINTR && !f_stopped) continue;
        if (sent <= 0) _exit(1);
        text += sent; left -= (size_t)sent;
    }
    _exit(result ? 0 : 1);
}
static bool start(struct pool *pool, struct worker *worker, size_t item, f_parallel_make make, void *context) {
    int ends[2]; pid_t pid;
    if (pipe(ends)) return false;
    if (fcntl(ends[0], F_SETFD, FD_CLOEXEC) || fcntl(ends[1], F_SETFD, FD_CLOEXEC) || (pid = fork()) < 0) {
        close(ends[0]); close(ends[1]);
        return false;
    }
    if (!pid) {
        close(ends[0]);
        for (unsigned i = 0; i < pool->slots; i++) if (pool->workers[i].pid) close(pool->workers[i].from);
        send_result(ends[1], make(context, item));
    }
    close(ends[1]);
    *worker = (struct worker){.pid = pid, .from = ends[0], .item = item};
    pool->running++;
    return true;
}
/* Frees the slot. Closing the pipe first lets a process that is still sending
 * end; its result counts only when it was complete and the process said so. */
static void finish(struct pool *pool, struct worker *worker, bool complete) {
    int status = 0; pid_t reaped;
    close(worker->from);
    do reaped = waitpid(worker->pid, &status, 0); while (reaped < 0 && errno == EINTR);
    if (complete && worker->text && reaped == worker->pid && WIFEXITED(status) && !WEXITSTATUS(status))
        json_object_array_put_idx(pool->results, worker->item, f_parse_value(worker->text));
    free(worker->text);
    *worker = (struct worker){0};
    pool->running--;
}
static void receive(struct pool *pool, struct worker *worker) {
    char *grown = realloc(worker->text, worker->size + READ_SIZE + 1);
    ssize_t got;
    if (!grown) { kill(worker->pid, SIGTERM); finish(pool, worker, false); return; }
    worker->text = grown;
    got = read(worker->from, worker->text + worker->size, READ_SIZE);
    if (got < 0 && errno == EINTR) return;
    if (got > 0) worker->size += (size_t)got;
    worker->text[worker->size] = '\0';
    if (worker->size > pool->limit) { kill(worker->pid, SIGTERM); finish(pool, worker, false); }
    else if (got <= 0) finish(pool, worker, !got);
}
static void receive_ready(struct pool *pool) {
    struct pollfd waits[F_PARALLEL]; struct worker *waiting[F_PARALLEL]; nfds_t count = 0;
    for (unsigned i = 0; i < pool->slots; i++) if (pool->workers[i].pid) {
        waits[count] = (struct pollfd){.fd = pool->workers[i].from, .events = POLLIN};
        waiting[count++] = &pool->workers[i];
    }
    if (poll(waits, count, STOP_CHECK_MS) <= 0) return;
    for (nfds_t i = 0; i < count; i++) if (waits[i].revents) receive(pool, waiting[i]);
}
static void stop_all(struct pool *pool) {
    for (unsigned i = 0; i < pool->slots; i++) if (pool->workers[i].pid) kill(pool->workers[i].pid, SIGTERM);
    for (unsigned i = 0; i < pool->slots; i++) if (pool->workers[i].pid) finish(pool, &pool->workers[i], false);
}
/* Starts items while a slot is free and returns the next one to start. Out of
 * processes or files, it waits for a running one to end; with none running
 * nothing would change, so that item is passed over without a result. */
static size_t start_next(struct pool *pool, size_t next, size_t count, f_parallel_make make, void *context) {
    for (unsigned i = 0; i < pool->slots && next < count; i++) {
        if (pool->workers[i].pid) continue;
        if (!start(pool, &pool->workers[i], next, make, context) && pool->running) break;
        next++;
    }
    return next;
}
json_object *f_parallel(size_t count, unsigned at_once, size_t limit, f_parallel_make make, void *context) {
    struct pool pool = {.slots = at_once && at_once < F_PARALLEL ? at_once : F_PARALLEL, .limit = limit, .results = json_object_new_array()};
    size_t next = 0;
    if (count) json_object_array_put_idx(pool.results, count - 1, NULL);
    while ((next < count || pool.running) && !f_stopped) {
        next = start_next(&pool, next, count, make, context);
        if (pool.running) receive_ready(&pool);
    }
    stop_all(&pool);
    return pool.results;
}
