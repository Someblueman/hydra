#define _XOPEN_SOURCE 700
#include "fleet/approval/approval.h"
#include "fleet/away/away.h"
#include "fleet/launch/launch.h"
#include "fleet/plan/plan.h"
#include "fleet/plan/plan_status.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/steps/steps.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "fleet/workflow/run_status.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The computer that does a plan for another one: the plan that arrived in
 * directory, $HYDRA_HOME/fleet/away/<id>, is an ordinary plan run of the
 * project here. It works from tree/ there, a worktree at the plan's commit. */

#define AWAY_NAME "fleet-away"
#define AWAY_START_TRIES 4800L
#define AWAY_NEVER "this plan was never started here"
#define AWAY_TAIL_LINES 25U
#define AWAY_TAIL_BYTES (64L * 1024L)
#define AWAY_TEXT 6000U

static json_object *refuse(const char *message) { return f_error(AWAY_NAME, "refused", message); }
static json_object *done(void) { return f_success(AWAY_NAME, json_object_new_object()); }
static const char *name_of(const char *path) { const char *name = strrchr(path, '/'); return name ? name + 1 : path; }

/* The plan's own names for its commits, which stay while its branches go. */
static bool ref_of(const char *kind, const char *directory, char ref[256]) { return !f_format(ref, 256, "refs/hydra/away-%s/%s", kind, name_of(directory)); }
/* Git in the project, without the user's own hooks. */
static bool git(const char *const words[]) {
    const char *args[16] = {"-c", "core.hooksPath=/dev/null"}; size_t at = 2;
    while (*words && at < 15) args[at++] = *words++;
    return !*words && !git_run(".", -1, args);
}

/* The directory of the plan's run. One that began after the wait for it ended
 * is recorded now. */
static bool run_of(const char *directory, char run[F_PATH]) {
    char digest[80], id[64], runs[F_PATH]; struct launch launch;
    f_record_copy(directory, "run-dir", run, F_PATH);
    if (*run) return true;
    f_record_copy(directory, "launch", digest, sizeof(digest));
    if (!*digest || !launch_find(&launch, digest)) return false;
    launch_run(&launch, id);
    return f_id(id) && run_status_runs(runs, "workflow", false) && !f_path(run, F_PATH, runs, id) && f_record_put(directory, "run-dir", run);
}

/* --- start --- */

static json_object *unpack(const char *directory, const char *commit) {
    char bundle[F_PATH], tree[F_PATH], ref[256];
    if (f_path(bundle, sizeof(bundle), directory, "source.bundle") || f_path(tree, sizeof(tree), directory, "tree") || !ref_of("source", directory, ref)) return refuse("the path of this plan is too long");
    if (f_record_file(directory, "source.bundle")) {
        if (!git((const char *const[]){"bundle", "unbundle", bundle, NULL})) return refuse("Git could not read the commits of this plan");
        (void)unlink(bundle);
    }
    if (!git((const char *const[]){"update-ref", ref, commit, NULL})) return refuse("the commit of this plan did not arrive");
    if (f_record_directory(directory, "tree")) return NULL;
    (void)git((const char *const[]){"worktree", "prune", NULL});
    return git((const char *const[]){"worktree", "add", "--quiet", "--detach", tree, commit, NULL}) ? NULL : refuse("Git could not check out the commit of this plan");
}
static json_object *unfit(json_object *problem) {
    struct hydra_text text = {0}; char *message; json_object *answer;
    hydra_text_format(&text, "the plan does not fit this computer: %s", f_string(f_field(problem, "error"), "message")); message = hydra_text_take(&text);
    answer = refuse(message ? message : "the plan does not fit this computer");
    free(message); json_object_put(problem);
    return answer;
}
static json_object *launch(const char *directory) {
    char compiled[F_PATH], bound[F_PATH], tree[F_PATH], digest[65], run[64], record[F_PATH]; json_object *plan, *problem;
    if (f_path(compiled, sizeof(compiled), directory, "compiled.json") || f_path(bound, sizeof(bound), directory, "bound.json") || f_path(tree, sizeof(tree), directory, "tree")) return refuse("the path of this plan is too long");
    if (!(plan = plan_read(compiled))) return refuse("the plan did not arrive whole");
    (void)unlink(bound);
    problem = away_rebind(plan, tree, bound, digest);
    json_object_put(plan);
    if (problem) return unfit(problem);
    if (!f_record_put(directory, "launch", digest)) return refuse("the host could not store the plan");
    /* It was placed here: it does not go on to yet another computer. */
    if (setenv("HYDRA_PLAN_HOST", "local", 1)) return refuse("the plan could not be started");
    if (!(problem = launch_start(&(struct launch_wish){.digest = digest, .compiled = bound, .root = tree}, run))) return run_of(directory, record) ? done() : refuse("the host could not store the plan");
    plan = refuse(f_string(f_field(problem, "error"), "message"));
    json_object_put(problem);
    return plan;
}
/* Starting twice is starting once: a request whose answer was lost comes
 * again. */
static json_object *start(const char *directory, const char *commit) {
    char run[F_PATH]; json_object *answer;
    if (run_of(directory, run)) return done();
    if (!f_lock_within(name_of(directory), "start a plan", AWAY_START_TRIES)) return refuse("this plan is already being started");
    if (run_of(directory, run)) answer = done();
    else if (!(answer = unpack(directory, commit))) answer = launch(directory);
    f_unlock(name_of(directory));
    return answer;
}

/* --- status --- */

/* Adds text of several lines as one, in which \n stands for the end of a line,
 * without anything a terminal could act on. */
static void add_line(struct hydra_text *out, size_t *total, bool *first, const char *line, size_t length) {
    char piece[2] = {0};
    if (*total > AWAY_TEXT) return;
    for (size_t i = 0; i < length; i++) *total += line[i] == '\\' ? 2 : line[i] == '\t' ? 4 : 1;
    if ((*total += 2) > AWAY_TEXT) return;
    if (!*first) hydra_text_add(out, "\\n");
    *first = false;
    for (size_t i = 0; i < length; i++) {
        piece[0] = line[i];
        if (line[i] == '\\') hydra_text_add(out, "\\\\");
        else if (line[i] == '\t') hydra_text_add(out, "    ");
        else if ((unsigned char)line[i] >= 32 && line[i] != 127) hydra_text_add(out, piece);
    }
}
struct joined { struct hydra_text text; size_t total; bool first; };
static void add_lines(struct joined *out, const char *text) {
    while (*text) {
        size_t length = strcspn(text, "\n");
        add_line(&out->text, &out->total, &out->first, text, length);
        text += length + (text[length] == '\n');
    }
}
/* The last lines of a file, or "". */
static char *tail(const char *directory, const char *name) {
    char path[F_PATH], *text = calloc(1, AWAY_TAIL_BYTES + 1); FILE *file = !text || f_path(path, sizeof(path), directory, name) ? NULL : fopen(path, "r"); size_t size, lines = 0, from;
    if (!file) return text;
    if (!fseek(file, 0, SEEK_END) && ftell(file) > AWAY_TAIL_BYTES) (void)fseek(file, -AWAY_TAIL_BYTES, SEEK_END); else rewind(file);
    size = fread(text, 1, AWAY_TAIL_BYTES, file);
    (void)fclose(file);
    for (size_t i = 0; i < size; i++) if (!text[i]) text[i] = ' ';
    for (from = size; from && lines <= AWAY_TAIL_LINES; from--) if (text[from - 1] == '\n' && from != size && ++lines == AWAY_TAIL_LINES) break;
    memmove(text, text + from, size - from + 1);
    return text;
}
/* The steps of the run in that state, "a, b", or "" for none. */
static char *steps_in(const char *run, const char *state) {
    char steps[F_PATH], step[F_PATH]; struct f_names names; struct hydra_text text = {0}; const char *between = "";
    if (f_path(steps, sizeof(steps), run, "steps") || !f_names_load(&names, steps, "")) return NULL;
    for (size_t i = 0; i < names.count; i++) {
        if (f_path(step, sizeof(step), steps, names.names[i]) || !f_record_is(step, "state", state)) continue;
        hydra_text_format(&text, "%s%s", between, names.names[i]); between = ", ";
    }
    f_names_free(&names);
    return hydra_text_take(&text);
}
/* The first failed step and the end of its output. */
static char *problem_of(const char *run) {
    char *step = steps_in(run, "failed"), record[F_PATH], attempt[F_PATH], number[32]; struct joined out = {.first = true}; struct hydra_text title = {0};
    static const char *const outputs[] = {"stdout", "stderr"};           /* tests report on either */
    if (step) step[strcspn(step, ",")] = '\0';
    if (!step || !*step) {
        hydra_text_format(&out.text, "No step failed; hydra plan review %s on that computer shows the run.", name_of(run));
        free(step);
        return hydra_text_take(&out.text);
    }
    hydra_text_format(&title, "Step %s failed there:", step);
    if (title.bytes) add_lines(&out, title.bytes);
    hydra_text_free(&title);
    if (!f_format(record, sizeof(record), "%s/steps/%s", run, step)) {
        f_record_copy(record, "attempts", number, sizeof(number));
        for (size_t i = 0; i < 2 && !f_format(attempt, sizeof(attempt), "%s/attempt-%s", record, number); i++) {
            char *text = tail(attempt, outputs[i]);
            if (text) add_lines(&out, text);
            free(text);
        }
    }
    free(step);
    return hydra_text_take(&out.text);
}
/* Adds the text, which it frees, unless there is none. */
static void add(json_object *data, const char *name, char *text) {
    if (text && *text) f_string_add(data, name, text);
    free(text);
}
/* The first step that waits for an answer of the user, with its request. */
static bool question(const char *run, char step[256], char request[F_PATH]) {
    char *waiting = steps_in(run, "waiting-approval"), *rest = NULL, id[64], record[F_PATH]; bool found = false;
    for (char *at = waiting ? strtok_r(waiting, ", ", &rest) : NULL; at && !found; at = strtok_r(NULL, ", ", &rest)) {
        if (f_format(record, sizeof(record), "%s/steps/%s", run, at) || f_copy(step, 256, at)) continue;
        f_record_copy(record, "request-id", id, sizeof(id));
        found = *id && !f_format(request, F_PATH, "%s/approvals/%s", run, id) && !f_record_directory(request, "decision");
    }
    free(waiting);
    return found;
}
static void add_question(json_object *data, const char *run) {
    char step[256], request[F_PATH], commit[80], head[512], about[640], *message, *review; struct joined text = {.first = true};
    if (!question(run, step, request)) return;
    message = f_record_text(request, "message");
    for (char *at = message; at && *at; at++) if (*at == '\t') *at = ' ';
    f_record_copy(request, "commit", commit, sizeof(commit)); f_record_copy(request, "head", head, sizeof(head));
    f_string_add(data, "question_step", step); add(data, "question", message);
    if (!f_format(about, sizeof(about), "commit %.12s on branch %s", commit, head)) f_string_add(data, "about", about);
    review = plan_findings(run, step);
    if (review) add_lines(&text, review);
    free(review);
    add(data, "review", hydra_text_take(&text.text));
}
static json_object *not_yet(const char *directory) {
    char digest[80], state[32] = "absent"; struct launch launch; json_object *data;
    f_record_copy(directory, "launch", digest, sizeof(digest));
    if (*digest && launch_find(&launch, digest)) launch_state(&launch, state);
    if (strcmp(state, "starting") && strcmp(state, "unknown")) return refuse(AWAY_NEVER);
    data = json_object_new_object(); f_string_add(data, "state", "starting");
    return f_success(AWAY_NAME, data);
}
static json_object *status(const char *directory) {
    char run[F_PATH], state[32]; json_object *data;
    if (!run_of(directory, run)) return not_yet(directory);
    f_record_copy(run, "state", state, sizeof(state));
    data = json_object_new_object(); f_string_add(data, "run", name_of(run));
    if (!strcmp(state, "succeeded") || !strcmp(state, "cancelled")) f_string_add(data, "state", state);
    else if (!strcmp(state, "failed") || !strcmp(state, "recovery-required")) {
        /* Only a person at this computer can say how a run in the latter goes on. */
        f_string_add(data, "state", "failed"); add(data, "problem", problem_of(run));
    } else { f_string_add(data, "state", "running"); add(data, "step", steps_in(run, "running")); add_question(data, run); }
    return f_success(AWAY_NAME, data);
}

/* --- result, decide, cancel, done --- */

static json_object *unchecked(json_object *problem, const char *run) {
    struct hydra_text text = {0}; char *message; json_object *answer;
    hydra_text_format(&text, "the plan has no checked commit; hydra plan review %s there shows why", name_of(run)); message = hydra_text_take(&text);
    answer = refuse(message ? message : "the plan has no checked commit");
    free(message); json_object_put(problem);
    return answer;
}
/* Packs the commits that the checks passed on, from the plan's first commit on. */
static json_object *result(const char *directory) {
    char run[F_PATH], worker[512], commit[65], id[65], ref[256], source[256], from[300], bundle[F_PATH]; json_object *problem, *data; char *first; bool packed;
    if (!run_of(directory, run)) return refuse(AWAY_NEVER);
    f_record_copy(run, "result-head", worker, sizeof(worker));
    if ((problem = plan_verified_commit(run, worker, commit, id))) return unchecked(problem, run);
    if (!ref_of("result", directory, ref) || !ref_of("source", directory, source) || f_format(from, sizeof(from), "^%s", source) || f_path(bundle, sizeof(bundle), directory, "result.bundle")) return refuse("the path of this plan is too long");
    packed = git((const char *const[]){"update-ref", ref, commit, NULL});
    first = git_answer(".", (const char *const[]){"rev-parse", source, NULL});
    /* Git refuses to pack no commits at all. */
    if (packed && (!first || strcmp(first, commit))) packed = git((const char *const[]){"bundle", "create", bundle, ref, from, NULL});
    free(first);
    if (!packed) return refuse("Git could not pack the result");
    data = json_object_new_object(); f_string_add(data, "commit", commit);
    return f_success(AWAY_NAME, data);
}
static json_object *decide(const char *directory, const char *decision, const char *step) {
    char path[F_PATH], asks[F_PATH], id[64], message[640]; struct approval_run run;
    if (!run_of(directory, path)) return refuse(AWAY_NEVER);
    if (f_format(asks, sizeof(asks), "%s/steps/%s", path, step) || !f_record_is(asks, "state", "waiting-approval"))
        return f_format(message, sizeof(message), "run %s asks nothing at step %s", name_of(path), step) ? refuse("the run asks nothing at that step") : refuse(message);
    f_record_copy(asks, "request-id", id, sizeof(id));
    approval_open(&run, path);
    /* An answer that is not recorded still makes the step ask again. */
    if (approval_answer(&run, id, decision, "")) { (void)approval_wake(&run); return done(); }
    (void)approval_wake(&run);
    return f_format(message, sizeof(message), "the code changed since step %s asked, or it was answered meanwhile; your answer was not recorded", step) ? refuse("your answer was not recorded") : refuse(message);
}
/* A hydra command of its own; what it prints is not for the other side. */
static bool hydra(const char *const words[]) {
    char *argv[12] = {(char *)f_hydra}; struct f_capture cap = {0}; size_t at = 1; bool good;
    while (*words && at < 11) argv[at++] = (char *)*words++;
    good = !f_run(argv, NULL, 0, 120, &cap) && !cap.status;
    f_capture_free(&cap);
    return good;
}
static bool goes_on(const char *run) {
    static const char *const ended[] = {"succeeded", "failed", "cancelled", "recovery-required"};
    for (size_t i = 0; i < sizeof(ended) / sizeof(ended[0]); i++) if (f_record_is(run, "state", ended[i])) return false;
    return true;
}
static json_object *cancel(const char *directory) {
    char run[F_PATH];
    if (!run_of(directory, run) || !goes_on(run)) return done();
    (void)hydra((const char *const[]){"workflow", "cancel", name_of(run), NULL});
    return f_record_is(run, "state", "running") ? refuse("the run could not be stopped") : done();
}
/* The next plan may use the same names. Commits that are in the result are
 * kept where the plan came from. */
static void remove_head(const char *branch, const char *kept) {
    char ref[600];
    if (!hydra((const char *const[]){"kill", "--force", "--protect-untracked", branch, NULL}) || f_format(ref, sizeof(ref), "refs/heads/%s", branch)) return;
    if (git((const char *const[]){"merge-base", "--is-ancestor", ref, kept, NULL})) (void)git((const char *const[]){"branch", "-D", branch, NULL});
}
static void remove_heads(const char *run, const char *kept) {
    char path[F_PATH]; json_object *compiled = f_path(path, sizeof(path), run, "compiled.json") ? NULL : plan_read(path), *steps = f_field(f_field(compiled, "plan"), "steps");
    for (size_t i = 0; i < away_length(steps); i++) {
        const char *branch = f_string(f_field(json_object_array_get_idx(steps, i), "args"), "branch");
        if (branch && plan_id(branch)) remove_head(branch, kept);
    }
    json_object_put(compiled);
}
/* The other side has what it needs. A result that arrived needs no heads here;
 * after a failure they stay, because they show what happened. */
static json_object *tidy(const char *directory) {
    static const char *const bundles[] = {"result.bundle", "source.bundle"}; char run[F_PATH], kept[256], source[256], path[F_PATH];
    if (!run_of(directory, run) || !ref_of("result", directory, kept) || !ref_of("source", directory, source)) return done();
    if (f_record_is(run, "state", "succeeded")) {
        remove_heads(run, kept);
        (void)git((const char *const[]){"update-ref", "-d", kept, NULL});
    }
    if (f_record_directory(directory, "tree") && !f_path(path, sizeof(path), directory, "tree")) (void)git((const char *const[]){"worktree", "remove", "--force", path, NULL});
    (void)git((const char *const[]){"update-ref", "-d", source, NULL});
    for (size_t i = 0; i < 2; i++) if (!f_path(path, sizeof(path), directory, bundles[i])) (void)unlink(path);
    return done();
}

json_object *away_receive(const char *op, const char *directory, const char *word, const char *step) {
    static const char *const callers[] = {"HYDRA_WORKTREE", "HYDRA_HEAD_ID", "HYDRA_INSTANCE_ID", "HYDRA_WORKFLOW_STEP"};
    static const struct { const char *op; json_object *(*act)(const char *directory); } acts[] = {{"status", status}, {"result", result}, {"cancel", cancel}, {"done", tidy}};
    /* An agent's environment is not the reason for what the user asked for. */
    for (size_t i = 0; i < sizeof(callers) / sizeof(callers[0]); i++) (void)unsetenv(callers[i]);
    if (setenv("HYDRA_NONINTERACTIVE", "1", 1) || setenv("HYDRA_NO_SWITCH", "1", 1)) return refuse("the host could not run Hydra");
    if (!strcmp(op, "start")) return start(directory, word);
    if (!strcmp(op, "decide")) return decide(directory, word, step);
    for (size_t i = 0; i < sizeof(acts) / sizeof(acts[0]); i++) if (!strcmp(op, acts[i].op)) return acts[i].act(directory);
    return refuse("unknown operation");
}
