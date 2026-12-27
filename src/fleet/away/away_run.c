#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE
#include "fleet/away/away.h"
#include "fleet/plan/plan.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include "fleet/support/sha256.h"
#include "fleet/task/task.h"
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* The away step of a run: it hands the plan to the host, follows it there and
 * leaves the commit that the host's checks passed on, on the worker head.
 * What it knows is in the run's directory away/, and the host knows the plan
 * by an ID made from the run's, so a step that starts again after a crash or
 * a lost connection goes on with the same plan. */

#define REQUEST_SECONDS 60U
#define START_SECONDS 300U
#define LONGEST_PAUSE 10
#define AWAY_REVISIONS 20U
#define SENT_REF "refs/hydra/away-sent/"

struct away {
    char run[F_PATH], directory[F_PATH], host[256], id[40], project[F_PATH], digest[65], commit[65], tree[F_PATH];
    char step[256], question[1100];
    time_t end;
    json_object *compiled;
};

static void complain(const char *text) { fprintf(stderr, "%s\n", text); }
static bool record(const struct away *a, const char *name, const char *text) {
    char path[F_PATH], line[2048];
    return !f_path(path, sizeof(path), a->directory, name) && !f_format(line, sizeof(line), "%s\n", text) && !f_write(path, line, strlen(line), true);
}
static bool recorded(const char *directory, const char *name, char *out, size_t size) {
    char *line = f_read_line(directory, name, 4096);
    bool found = line && *line && !f_copy(out, size, line);
    free(line);
    return found;
}
static void forget(const struct away *a, const char *name) {
    char path[F_PATH];
    if (!f_path(path, sizeof(path), a->directory, name)) (void)unlink(path);
}
static json_object *about(const struct away *a) {
    json_object *args = json_object_new_object();
    f_string_add(args, "project", a->project); f_string_add(args, "id", a->id);
    return args;
}
static bool ok(json_object *reply) { return json_object_get_boolean(f_field(reply, "ok")); }
/* The host answered and refused: asking again changes nothing. */
static bool refused(json_object *reply) {
    static const char *const codes[] = {"refused", "invalid_input", "unmapped_project", "not_found", "damaged", "io_failed", "version_mismatch", "capability_unavailable", "unknown_host", NULL};
    const char *code = f_string(f_field(reply, "error"), "code");
    return code && f_listed(codes, code);
}
static void pause_for(int seconds) {
    struct timespec delay = {seconds, 0};
    (void)nanosleep(&delay, NULL);
}
/* Asks until the host answers: a computer that sleeps or a connection that
 * drops for a while does not end the step. NULL when the step is over. */
static bool over(const struct away *a) { return f_stopped || time(NULL) >= a->end; }
static json_object *ask(const struct away *a, const char *op, json_object *args, unsigned seconds) {
    int wait = 1;
    bool lost = false;
    while (!over(a)) {
        json_object *reply = away_request(a->host, op, args, seconds);
        if (ok(reply) || refused(reply)) { if (lost) printf("Connected to %s again.\n", a->host); return reply; }
        if (!lost && !f_stopped) printf("No connection to %s; trying again until there is one.\n", a->host);
        (void)fflush(stdout);
        lost = true;
        json_object_put(reply);
        pause_for(wait);
        wait = wait * 2 > 60 ? 60 : wait * 2;
    }
    return NULL;
}
/* Whether the reply is a success; prints why when it is not. Releases it. */
static bool accept(json_object *reply, const char *host, const char *what) {
    bool good = ok(reply);
    if (!good && !f_stopped) fprintf(stderr, "%s could not %s: %s\n", host, what, f_string(f_field(reply, "error"), "message") ? f_string(f_field(reply, "error"), "message") : "no answer");
    json_object_put(reply);
    return good;
}

static bool open_away(struct away *a, const char *run, const char *tree) {
    char path[F_PATH], id[256], hash[65], expected[65];
    memset(a, 0, sizeof(*a));
    if (f_copy(a->run, sizeof(a->run), run) || f_path(a->directory, sizeof(a->directory), run, "away") || f_copy(a->tree, sizeof(a->tree), tree) || !recorded(a->directory, "host", a->host, sizeof(a->host)) ||
        !recorded(run, "run-id", id, sizeof(id)) || !recorded(a->directory, "plan", expected, sizeof(expected)) ||
        f_path(path, sizeof(path), a->directory, "compiled.json") || !(a->compiled = plan_read(path)) || plan_digest(a->compiled, a->digest) || strcmp(a->digest, expected)) return false;
    f_sha256_text(id, strlen(id), hash);
    return !f_format(a->id, sizeof(a->id), "away_%.32s", hash) && !f_copy(a->commit, sizeof(a->commit), f_string(f_field(a->compiled, "source"), "commit"));
}

/* The path of the project on the host, asked for once. */
static bool find_project(struct away *a) {
    json_object *args, *reply;
    bool found;
    if (recorded(a->directory, "project", a->project, sizeof(a->project))) return true;
    args = json_object_new_object();
    json_object_object_add(args, "roots", away_roots(a->tree)); json_object_object_add(args, "tools", json_object_new_array());
    /* No answer to this one also means a Hydra that is too old. */
    reply = away_request(a->host, "facts", args, REQUEST_SECONDS);
    json_object_put(args);
    found = f_string(f_field(reply, "data"), "project") && !f_copy(a->project, sizeof(a->project), f_string(f_field(reply, "data"), "project"));
    if (!found && !f_stopped) fprintf(stderr, reply ? "%s does not have this project.\n" : "%s cannot be reached, or its Hydra is too old for this.\n", a->host);
    json_object_put(reply);
    return found && record(a, "project", a->project);
}

/* Commits the host may have: the plan's, then ever older ones. */
static json_object *candidates(const struct away *a) {
    char *argv[] = {"rev-list", "--first-parent", "--max-count=4000", (char *)a->commit, NULL};
    struct f_capture cap = {0};
    json_object *list = json_object_new_array(), *roots = away_roots(a->tree);
    size_t at = 0, next = 0;
    if (!task_git(a->tree, argv, &cap))
        for (char *line = strtok(cap.out, "\n"); line && away_length(list) < 100; line = strtok(NULL, "\n"), at++) {
            if (at < next) continue;
            json_object_array_add(list, json_object_new_string(line));
            next = at < 60 ? at + 1 : at + at / 8;
        }
    f_capture_free(&cap);
    for (size_t i = 0; i < away_length(roots); i++) json_object_array_add(list, json_object_get(json_object_array_get_idx(roots, i)));
    json_object_put(roots);
    return list;
}
/* Writes the commits the host lacks to path. 1 when it lacks none. */
static int bundle_for(const struct away *a, json_object *have, const char *path) {
    char ref[128], not[AWAY_REVISIONS][68];
    char *update[] = {"update-ref", ref, (char *)a->commit, NULL}, *argv[AWAY_REVISIONS + 5] = {"bundle", "create", (char *)path, ref};
    size_t count = 0;
    if (f_format(ref, sizeof(ref), SENT_REF "%s", a->id)) return -1;
    if (f_json_listed(have, a->commit)) return 1;
    /* The newest come first, and what they reach is implied. */
    for (size_t i = 0; i < away_length(have) && count < AWAY_REVISIONS; i++) {
        if (f_format(not[count], sizeof(not[count]), "^%s", f_text(json_object_array_get_idx(have, i)))) return -1;
        argv[4 + count] = not[count]; count++;
    }
    argv[4 + count] = NULL;
    return task_git_ok(a->tree, update) || task_git_ok(a->tree, argv) ? -1 : 0;
}
static bool send_file(const struct away *a, const char *path) {
    char *bytes = malloc(AWAY_CHUNK), *hex = malloc(AWAY_CHUNK * 2 + 1);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t size = 0;
    int64_t offset = 0;
    bool good = bytes && hex && fd >= 0;
    while (good && (size = pread(fd, bytes, AWAY_CHUNK, (off_t)offset)) > 0) {
        json_object *args = about(a);
        for (ssize_t i = 0; i < size; i++) (void)snprintf(hex + 2 * i, 3, "%02x", (unsigned char)bytes[i]);
        f_int_add(args, "offset", offset); f_string_add(args, "hex", hex);
        good = accept(ask(a, "put", args, START_SECONDS), a->host, "store the commits");
        json_object_put(args);
        offset += size;
    }
    if (fd >= 0) close(fd);
    free(bytes); free(hex);
    return good && !size;
}
/* Sends what the host lacks; digest is "" when that is nothing. */
static bool send_commits(const struct away *a, char digest[65]) {
    json_object *args = about(a), *reply;
    char path[F_PATH], ref[128];
    char *drop[] = {"update-ref", "-d", ref, NULL};
    int made = -1;
    digest[0] = '\0';
    json_object_object_add(args, "commits", candidates(a));
    reply = ask(a, "have", args, REQUEST_SECONDS);
    if (ok(reply) && !f_path(path, sizeof(path), a->directory, "source.bundle")) {
        forget(a, "source.bundle");
        made = bundle_for(a, f_field(f_field(reply, "data"), "have"), path);
    }
    json_object_put(args);
    if (!accept(reply, a->host, "say which commits it has")) return false;
    if (made < 0) complain("The commits of this plan could not be packed; see git bundle create.");
    if (!made && (f_hash(path, digest) || !send_file(a, path))) made = -1;
    if (!f_format(ref, sizeof(ref), SENT_REF "%s", a->id)) (void)task_git_ok(a->tree, drop);
    forget(a, "source.bundle");
    return made >= 0;
}
static bool start(const struct away *a) {
    json_object *args;
    char started[64], digest[65];
    bool good;
    if (recorded(a->directory, "started", started, sizeof(started))) return true;
    printf("Sending the plan to %s.\n", a->host); (void)fflush(stdout);
    if (!send_commits(a, digest)) return false;
    args = about(a);
    f_string_add(args, "commit", a->commit); json_object_object_add(args, "compiled", json_object_get(a->compiled));
    if (digest[0]) f_string_add(args, "bundle_sha256", digest);
    good = accept(ask(a, "start", args, START_SECONDS), a->host, "start the plan");
    json_object_put(args);
    return good && record(a, "started", "yes");
}

/* Text of several lines, which the host sends as one. */
static void unfold(FILE *out, const char *text) {
    for (const char *at = text; *at; at++) {
        if (at[0] == '\\' && at[1]) { at++; fputc(*at == 'n' ? '\n' : *at, out); }
        else fputc((unsigned char)*at < 32 || *at == 127 ? ' ' : *at, out);
    }
    fputc('\n', out);
}
/* The conversation the plan came from hears of the question. */
static void tell(const struct away *a) {
    char *argv[] = {(char *)f_hydra, "fleet-away", "asked", (char *)a->run, NULL};
    struct f_capture cap = {0};
    (void)f_run(argv, NULL, 0, 30, &cap);
    f_capture_free(&cap);
}
/* What the plan asks the user, for hydra plan status and hydra plan decide. */
static void record_question(struct away *a, json_object *status) {
    const char *review = f_string(status, "review"), *step = f_string(status, "question_step"), *about = f_string(status, "about");
    char path[F_PATH];
    FILE *out;
    forget(a, "review");
    if (review && !f_path(path, sizeof(path), a->directory, "review") && (out = fopen(path, "w"))) { unfold(out, review); fclose(out); }
    (void)record(a, "question-step", step ? step : "-"); (void)record(a, "about", about ? about : "its work"); (void)record(a, "question", a->question);
    tell(a);
}
/* What changed since the host was last asked. */
static void follow(struct away *a, json_object *status) {
    const char *question = f_string(status, "question"), *run = f_string(status, "run"), *step = f_string(status, "step");
    char known[256];
    if (run && !recorded(a->directory, "run", known, sizeof(known))) {
        (void)record(a, "run", run);
        printf("The plan runs on %s as %s.\n", a->host, run);
    }
    if (step && strcmp(step, a->step)) {
        (void)f_format(a->step, sizeof(a->step), "%.250s", step);
        printf("Now on %s: %s\n", a->host, a->step);
    }
    if (question && strcmp(question, a->question)) {
        (void)f_format(a->question, sizeof(a->question), "%.1000s", question);
        record_question(a, status);
        printf("%s asks: %s\n", a->host, a->question);
    } else if (!question && a->question[0]) { a->question[0] = '\0'; forget(a, "question"); }
    (void)fflush(stdout);
}
/* Passes the user's answer on, which hydra plan decide left in the run. */
static bool answer(struct away *a) {
    char decision[32], step[256];
    json_object *args;
    if (!recorded(a->directory, "decision", decision, sizeof(decision)) || !recorded(a->directory, "question-step", step, sizeof(step))) return true;
    args = about(a); f_string_add(args, "decision", decision); f_string_add(args, "step", step);
    (void)accept(ask(a, "decide", args, START_SECONDS), a->host, "take your answer");
    json_object_put(args);
    if (over(a)) return false;
    a->question[0] = '\0'; forget(a, "question"); forget(a, "decision");
    return true;
}
/* Waits for the end of the plan. NULL when the step is stopped. */
static json_object *wait_for_end(struct away *a) {
    int wait = 1;
    while (!over(a) && answer(a)) {
        json_object *args = about(a), *reply = ask(a, "status", args, REQUEST_SECONDS);
        const char *state = f_string(f_field(reply, "data"), "state");
        json_object_put(args);
        if (!reply) return NULL;
        if (!ok(reply)) { (void)accept(reply, a->host, "say how the plan goes"); return NULL; }
        if (state && (!strcmp(state, "succeeded") || !strcmp(state, "failed") || !strcmp(state, "cancelled"))) return reply;
        follow(a, f_field(reply, "data"));
        json_object_put(reply);
        pause_for(wait);
        if (wait < LONGEST_PAUSE) wait++;
        if (a->question[0]) wait = 2;
    }
    return NULL;
}

/* Reads one piece of the result into fd. 1 when there is more. */
static int fetch_piece(const struct away *a, int fd, int64_t *offset, char digest[65]) {
    json_object *args = about(a), *reply, *data;
    const char *hex;
    char *bytes = NULL;
    size_t size;
    int more = -1;
    f_int_add(args, "offset", *offset);
    reply = ask(a, "get", args, START_SECONDS); data = f_field(reply, "data"); hex = f_string(data, "hex");
    size = hex ? strlen(hex) / 2 : 0;
    if (ok(reply) && hex && f_string(data, "sha256") && !f_copy(digest, 65, f_string(data, "sha256")) && (bytes = malloc(size + 1)) &&
        !f_hex_decode(hex, size, bytes) && !f_write_all(fd, bytes, size)) {
        *offset += (int64_t)size;
        more = size && *offset < json_object_get_int64(f_field(data, "size"));
    }
    free(bytes); json_object_put(args); json_object_put(reply);
    return more;
}
static bool fetch(const struct away *a, const char *path) {
    char digest[65] = "", actual[65];
    int64_t offset = 0;
    int fd, more = -1;
    (void)unlink(path);
    if ((fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)) < 0) return false;
    while ((more = fetch_piece(a, fd, &offset, digest)) > 0) {}
    if (close(fd)) more = -1;
    return !more && !f_hash(path, actual) && !strcmp(actual, digest);
}
/* The commit has to continue from the one that was sent. The user's own
 * hooks stay out of it, as with every commit Hydra makes for a plan. */
static bool take(const struct away *a, const char *path, const char *commit) {
    char ref[128];
    char *unbundle[] = {"bundle", "unbundle", (char *)path, NULL}, *continues[] = {"merge-base", "--is-ancestor", (char *)a->commit, (char *)commit, NULL};
    char *forward[] = {"merge", "--ff-only", "--quiet", (char *)commit, NULL}, *update[] = {"update-ref", ref, (char *)commit, NULL};
    if (f_format(ref, sizeof(ref), AWAY_REFS "%s", a->digest)) return false;
    if (strcmp(commit, a->commit) && (!fetch(a, path) || task_git_ok(a->tree, unbundle))) return false;
    return!task_git_ok(a->tree, continues) && !task_git_ok(a->tree, forward) && !task_git_ok(a->tree, update);
}
/* Ends what is left of the plan there. */
static void leave(const struct away *a, const char *op) {
    json_object *args = about(a);
    json_object_put(away_request(a->host, op, args, 30));
    json_object_put(args);
}
static bool bring_back(const struct away *a) {
    json_object *args = about(a), *reply = ask(a, "result", args, START_SECONDS);
    char path[F_PATH], commit[65] = "";
    bool good = ok(reply) && f_string(f_field(reply, "data"), "commit") && !f_copy(commit, sizeof(commit), f_string(f_field(reply, "data"), "commit"));
    if (!accept(reply, a->host, "hand over the result")) good = false;
    if (good && (f_path(path, sizeof(path), a->directory, "result.bundle") || (!task_hex(commit, 40) && !task_hex(commit, 64)) || !take(a, path, commit))) {
        good = false;
        if (!f_stopped) fprintf(stderr, "The result did not arrive whole. It is still on %s: hydra plan status shows where.\n", a->host);
    }
    forget(a, "result.bundle");
    if (good) {
        printf("The checks passed on %s. Its commit %.12s is here.\n", a->host, commit);
        (void)record(a, "result", commit);
        /* The branches stay there; a host that cannot tidy up now is no failure. */
        leave(a, "done");
    }
    json_object_put(args);
    return good;
}

static void explain_failure(const struct away *a, json_object *status) {
    const char *problem = f_string(status, "problem"), *run = f_string(status, "run");
    fprintf(stderr, "The plan %s on %s%s%s.\n", !strcmp(f_string(status, "state"), "cancelled") ? "was cancelled" : "failed", a->host, run ? ", run " : "", run ? run : "");
    if (problem) unfold(stderr, problem);
    fprintf(stderr, "Its branches are still there: hydra plan review %s on %s shows the run.\n", run ? run : "", a->host);
    leave(a, "done");
}
/* A cancelled run here, or one that is out of time, ends the plan there too. A
 * step that was only interrupted leaves it alone and goes on with it later. */
static bool abandoned(const struct away *a, const char *run) {
    char path[F_PATH];
    bool cancelled = f_stopped && !f_path(path, sizeof(path), run, "cancel-requested") && !access(path, F_OK), late = !f_stopped && time(NULL) >= a->end;
    if (late) complain("This took longer than a plan on another computer may.");
    return (cancelled || late) && a->project[0];
}
static void cancel(const struct away *a) {
    sig_atomic_t stopped = f_stopped;
    json_object *args = about(a);
    f_stopped = 0;
    if (!accept(away_request(a->host, "cancel", args, 30), a->host, "cancel the plan")) complain("It may still run there.");
    json_object_put(args);
    leave(a, "done");
    f_stopped = stopped;
}

static bool finish(struct away *a, json_object *end) {
    json_object *status = f_field(end, "data");
    follow(a, status);
    if (!strcmp(f_string(status, "state"), "succeeded")) return bring_back(a);
    explain_failure(a, status);
    return false;
}
/* When this step is started again, the process that followed the plan before
 * may live on without the step it belonged to. Only one follows it at a time;
 * the system gives the lock back however a process ends. -1 when the step is
 * over first. */
static int take_turn(const struct away *a) {
    char path[F_PATH];
    int fd = f_path(path, sizeof(path), a->directory, "follower") ? -1 : open(path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    bool told = false;
    while (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB)) {
        if (over(a)) { close(fd); return -1; }
        if (!told) { puts("The process that followed this plan before is still at it; waiting for it."); (void)fflush(stdout); }
        told = true;
        pause_for(1);
    }
    return fd;
}
/* Whether the follower before this one brought the result already. */
static bool brought(const struct away *a) {
    char commit[65];
    char *here[] = {"merge-base", "--is-ancestor", commit, "HEAD", NULL};
    if (!recorded(a->directory, "result", commit, sizeof(commit)) || task_git_ok(a->tree, here)) return false;
    printf("The commit %.12s from %s is here already.\n", commit, a->host);
    return true;
}
static bool see_through(struct away *a) {
    json_object *end = NULL;
    int turn = take_turn(a);
    bool good = turn >= 0 && (brought(a) || (find_project(a) && start(a) && (end = wait_for_end(a)) && finish(a, end)));
    json_object_put(end);
    if (turn >= 0) close(turn);
    return good;
}

/* away-run <run-dir> <worktree> <seconds> */
json_object *away_run_cli(int argc, char **argv) {
    struct away a;
    bool good;
    if (argc != 4 || !open_away(&a, argv[1], argv[2])) return plan_failure("workflow plan", "invalid_away", "the run does not say which plan another computer does", "approve the plan again");
    a.end = time(NULL) + (time_t)strtol(argv[3], NULL, 10);
    good = see_through(&a);
    if (!good && abandoned(&a, argv[1])) cancel(&a);
    json_object_put(a.compiled);
    /* main reports an interruption by its signal. */
    return good || f_stopped ? NULL : plan_failure("workflow plan", "away_failed", "the plan did not succeed on the other computer", "see what this step printed");
}
