#define _XOPEN_SOURCE 700
#include "fleet/support/parallel.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
const char *f_home, *f_hydra;

/* Every item arrives through one pipe and leaves through another, so the test
 * says who runs together and does not measure time. */
struct meeting { int arrived[2], leave[2]; };
static void meeting_open(struct meeting *meeting) { assert(!pipe(meeting->arrived) && !pipe(meeting->leave)); }
static void meeting_close(struct meeting *meeting) {
    close(meeting->arrived[0]); close(meeting->arrived[1]); close(meeting->leave[0]); close(meeting->leave[1]);
}
static json_object *number(size_t value) {
    json_object *out = json_object_new_object();
    json_object_object_add(out, "item", json_object_new_int64((int64_t)value));
    return out;
}
static bool is_number(json_object *results, size_t item) {
    return f_number_is(json_object_array_get_idx(results, item), "item", (int)item);
}
static void pause_ms(long ms) { struct timespec pause = {0, ms * 1000000L}; nanosleep(&pause, NULL); }
static void no_children(void) { assert(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD); }

/* The last of eight to arrive lets all eight go: only possible at once. */
static json_object *meet(void *context, size_t item) {
    struct meeting *meeting = context; char mark = 'x'; char all[8]; size_t got = 0;
    alarm(20);
    assert(write(meeting->arrived[1], &mark, 1) == 1);
    if (item == 7) {
        while (got < 8) { ssize_t more = read(meeting->arrived[0], all, 8 - got); assert(more > 0); got += (size_t)more; }
        assert(write(meeting->leave[1], all, 8) == 8);
    }
    assert(read(meeting->leave[0], &mark, 1) == 1);
    return number(item);
}
static void at_once_cases(void) {
    struct meeting meeting; json_object *results;
    meeting_open(&meeting);
    results = f_parallel(8, 8, 4096, meet, &meeting);
    assert(json_object_array_length(results) == 8);
    for (size_t i = 0; i < 8; i++) assert(is_number(results, i));
    json_object_put(results); meeting_close(&meeting); no_children();
}

/* A token is taken for as long as an item runs. With three tokens and three at
 * a time nobody ever finds the pipe empty. */
static json_object *take_token(void *context, size_t item) {
    int *tokens = context; char token; bool taken = read(tokens[0], &token, 1) == 1;
    pause_ms(2);
    if (taken) assert(write(tokens[1], &token, 1) == 1);
    return taken ? number(item) : NULL;
}
static void limit_cases(void) {
    int tokens[2]; json_object *results;
    assert(!pipe(tokens) && !fcntl(tokens[0], F_SETFL, O_NONBLOCK) && write(tokens[1], "xxx", 3) == 3);
    results = f_parallel(40, 3, 4096, take_token, tokens);
    assert(json_object_array_length(results) == 40);
    for (size_t i = 0; i < 40; i++) assert(is_number(results, i));
    json_object_put(results); close(tokens[0]); close(tokens[1]); no_children();
}

enum { FINE, NOTHING, EXITS, KILLED, LARGE, TOO_LARGE, KINDS };
static json_object *mixed(void *context, size_t item) {
    static char text[400001]; json_object *out;
    (void)context;
    switch (item) {
    case NOTHING: return NULL;
    case EXITS: _exit(3);
    case KILLED: raise(SIGKILL); return NULL;
    case LARGE: case TOO_LARGE:
        memset(text, 'a', item == LARGE ? 200000 : 400000);
        out = number(item); f_string_add(out, "text", text);
        return out;
    default: return number(item);
    }
}
/* One bad item costs its own result only. LARGE is more than a pipe holds. */
static void failure_cases(void) {
    json_object *results = f_parallel(KINDS, 0, 300000, mixed, NULL);
    assert(json_object_array_length(results) == KINDS);
    assert(is_number(results, FINE) && is_number(results, LARGE));
    assert(strlen(f_string(json_object_array_get_idx(results, LARGE), "text")) == 200000);
    assert(!json_object_array_get_idx(results, NOTHING) && !json_object_array_get_idx(results, EXITS));
    assert(!json_object_array_get_idx(results, KILLED) && !json_object_array_get_idx(results, TOO_LARGE));
    json_object_put(results); no_children();
    results = f_parallel(0, 4, 4096, mixed, NULL);
    assert(json_object_array_length(results) == 0);
    json_object_put(results);
}

static void stop(int signal_number) { f_stopped = signal_number; }
static json_object *stop_parent(void *context, size_t item) {
    (void)context;
    if (item == 1) kill(getppid(), SIGUSR1);
    while (!f_stopped) pause_ms(1);
    return number(item);
}
/* A stop request ends the running ones, starts no more and leaves nobody. */
static void stop_cases(void) {
    struct sigaction action = {0}; json_object *results;
    action.sa_handler = stop;
    assert(!sigaction(SIGUSR1, &action, NULL) && !sigaction(SIGTERM, &action, NULL));
    results = f_parallel(6, 2, 4096, stop_parent, NULL);
    assert(f_stopped == SIGUSR1 && json_object_array_length(results) == 6);
    for (size_t i = 0; i < 6; i++) assert(!json_object_array_get_idx(results, i));
    json_object_put(results); no_children();
    f_stopped = 0;
}
int main(void) {
    alarm(60);
    at_once_cases(); limit_cases(); failure_cases(); stop_cases();
    puts("parallel: ok");
    return 0;
}
