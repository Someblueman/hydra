#define _POSIX_C_SOURCE 200809L
#include "fleet/plan/epic.h"
#include "fleet/support/files.h"
#include "hydra_text.h"
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* What Hydra does by itself about a part whose plan failed. A step that failed
 * or ran out of time is tried again from the epic's branch, and the new
 * attempt hears why the one before failed. When the tries the user allows are
 * used up, an agent plans the part anew with the user. A run the user
 * cancelled, a rejection and a plan that cannot start are left to the user. */
#define WHY_OUTPUT 600U

static json_object *unreadable(void) {
    return plan_failure("epic", "epic_not_found", "there is no such epic, or its records are damaged", "see hydra epic list");
}

static char *line_of(const char *directory, const char *name) {
    char *line = f_read_line(directory, name, 4096);
    return line ? line : strdup("");
}

static bool write_text(const char *directory, const char *name, const char *text) {
    char path[F_PATH];
    return !f_path(path, sizeof(path), directory, name) && !f_write(path, text, strlen(text), true);
}

static void forget(const char *directory, const char *name) {
    char path[F_PATH];
    if (!f_path(path, sizeof(path), directory, name)) (void)unlink(path);
}

/* The end of what one of the step's streams printed, on one line; false when
 * it printed nothing. */
static bool stream_end(struct hydra_text *why, const char *attempt, const char *name) {
    char path[F_PATH], *text = f_path(path, sizeof(path), attempt, name) ? NULL : f_read(path, 4U * 1024U * 1024U), *end;
    size_t length = text ? strlen(text) : 0;
    while (length && strchr(" \t\r\n", text[length - 1])) text[--length] = '\0';
    if (!length) { free(text); return false; }
    end = text + (length > WHY_OUTPUT ? length - WHY_OUTPUT : 0);
    /* Never start inside a character. */
    while ((*end & 0xC0) == 0x80) end++;
    plan_clean(end, false);
    hydra_text_format(why, "; it ended with: %s", end);
    free(text);
    return true;
}
static void output_end(struct hydra_text *why, const char *attempt) {
    if (!stream_end(why, attempt, "stderr")) (void)stream_end(why, attempt, "stdout");
}

static void say_why(struct hydra_text *why, const char *step, const char *class, const char *code, const char *attempt) {
    if (!strcmp(class, "timeout")) hydra_text_format(why, "its step %s ran out of time", step);
    else hydra_text_format(why, "its step %s failed (exit %s)", step, code && code[0] ? code : "unknown");
    output_end(why, attempt);
}

enum step_end { STEP_FINE, STEP_MENDABLE, STEP_FINAL };
/* How the step ended: failed in a way another attempt may mend, with why;
 * failed for good, as when the user rejected it, which leaves no failure
 * class; or not failed at all. */
static enum step_end step_failure(const char *run, const char *step, struct hydra_text *why) {
    char steps[F_PATH], attempt[F_PATH], *state, *class = NULL, *code = NULL;
    enum step_end end = STEP_FINE;
    if (f_format(steps, sizeof(steps), "%s/steps/%s", run, step)) return STEP_FINAL;
    state = line_of(steps, "state");
    if (state && !strcmp(state, "failed")) {
        end = STEP_FINAL;
        if (!plan_attempt_directory(run, step, attempt)) { class = line_of(attempt, "failure-class"); code = line_of(attempt, "exit-code"); }
        if (class && (!strcmp(class, "failure") || !strcmp(class, "timeout"))) end = STEP_MENDABLE;
    }
    if (end == STEP_MENDABLE && !why->length) say_why(why, step, class, code, attempt);
    free(state); free(class); free(code);
    return end;
}

static bool there(const char *directory, const char *name) {
    char path[F_PATH];
    return !f_path(path, sizeof(path), directory, name) && !access(path, F_OK);
}

/* Why the run failed, caller-owned; NULL when another attempt would not help
 * or the user ended it. Steps that run side by side can end differently: one
 * that the user rejected, or a cancellation, settles it for the whole run. */
static char *run_failure(const char *run) {
    char steps[F_PATH], *state = line_of(run, "state");
    struct hydra_text why = {0};
    bool failed = state && !strcmp(state, "failed") && !there(run, "cancel-requested") && !there(run, "cancel-started-at"), final = false;
    DIR *directory = failed && !f_path(steps, sizeof(steps), run, "steps") ? opendir(steps) : NULL;
    struct dirent *entry;
    free(state);
    while (directory && !final && (entry = readdir(directory)))
        final = plan_id(entry->d_name) && step_failure(run, entry->d_name, &why) == STEP_FINAL;
    if (directory) closedir(directory);
    if (final || !why.length) { hydra_text_free(&why); return NULL; }
    return hydra_text_take(&why);
}

static long number_in(const char *directory, const char *name, long otherwise) {
    char *line = line_of(directory, name), *end = NULL;
    long value = line && line[0] ? strtol(line, &end, 10) : otherwise;
    if (end && *end) value = otherwise;
    free(line);
    return value;
}

static bool write_number(const char *directory, const char *name, long value) {
    char text[32];
    return !f_format(text, sizeof(text), "%ld", value) && write_text(directory, name, text);
}

/* Lets the part start over, as hydra epic retry does for the user. */
static bool start_over(const char *own, const struct epic_part *part, const char *why) {
    if (!write_text(own, "failure", why) || !write_text(own, "retried", part->run)) return false;
    forget(own, "launch"); forget(own, "problem"); forget(own, "head");
    return true;
}

/* Why a part in trouble can be started over, caller-owned, and under which
 * name the caller tells it; NULL when it is left as it is. A result that no
 * longer merges is done again on the branch as the other parts left it. */
static char *trouble(const struct epic_part *part, const char *run, const char **kind) {
    struct hydra_text why = {0};
    *kind = "retry";
    if (part->state == EPIC_FAILED && !part->problem[0]) return run_failure(run);
    if (part->state != EPIC_CONFLICT || !strstr(part->problem, "conflict") || !part->worker[0]) return NULL;
    *kind = "conflict";
    hydra_text_format(&why, "its work was finished, but it no longer merges onto the epic's branch, because other parts changed the same files meanwhile. "
                      "That work is on the branch %s: bring it onto the branch you start from, by merging it and resolving the conflicts or by doing it again there, "
                      "and keep what the other parts did", part->worker);
    return hydra_text_take(&why);
}

/* One part in trouble: tried again, handed to an agent that plans it anew, or
 * left as it is. Prints what was done, for the caller to tell. A conflict is
 * never planned anew: when the tries are used up it waits for the user. */
static void recover_part(const struct epic_part *part, const char *project, const char *directory, long retries) {
    char own[F_PATH], run[F_PATH], *why;
    const char *kind = "";
    long tried;
    if (!part->planned || !part->run[0]) return;
    if (f_format(own, sizeof(own), "%s/parts/%s", directory, part->id) || f_format(run, sizeof(run), "%s/workflows/runs/%s", project, part->run)) return;
    if (f_mkdirs(own) || !(why = trouble(part, run, &kind))) return;
    tried = number_in(own, "auto", 0);
    if (tried < retries) {
        if (start_over(own, part, why) && write_number(own, "attempt", number_in(own, "attempt", 1) + 1) && write_number(own, "auto", tried + 1))
            printf("%s\t%s\t%ld\t%ld\t%s\n", kind, part->id, tried + 1, retries, why);
    } else if (part->state == EPIC_FAILED && write_number(own, "replan", (long)time(NULL)) && start_over(own, part, why)) {
        printf("replan\t%s\t%ld\t%ld\t%s\n", part->id, tried, retries, why);
    }
    free(why);
}

/* A part whose run stopped moving is told once for each run. */
static void stalled_part(const struct epic_part *part, const char *directory) {
    char own[F_PATH], *told;
    if (!part->stalled || f_format(own, sizeof(own), "%s/parts/%s", directory, part->id)) return;
    told = line_of(own, "stalled");
    if (told && strcmp(told, part->run) && f_mkdirs(own) == 0 && write_text(own, "stalled", part->run)) printf("stalled\t%s\t%s\t-\t-\n", part->id, part->run);
    free(told);
}

/* epic-recover <project> <epic> <worktree> <retries>: starts failed parts over
 * as far as the user allows, and prints one row for each thing done:
 * retry|conflict|replan|stalled, the part, and what the caller says about it. */
static json_object *recover_command(int argc, char **argv) {
    struct epic epic;
    char directory[F_PATH], *end = NULL;
    long retries = argc == 5 ? strtol(argv[4], &end, 10) : -1;
    if (retries < 0 || retries > EPIC_RETRIES || !end || *end) return plan_failure("epic", "invalid_arguments", "use epic-recover <project> <epic> <worktree> <retries>", "run hydra epic --help");
    if (f_format(directory, sizeof(directory), "%s/epics/%s", argv[1], argv[2]) || !epic_load(&epic, argv[1], argv[2], "approved.json", argv[3])) return unreadable();
    for (size_t i = 0; i < epic.count; i++) {
        if (retries) recover_part(&epic.part[i], argv[1], directory, retries);
        stalled_part(&epic.part[i], directory);
    }
    epic_free(&epic);
    return NULL;
}

json_object *epic_recover_cli(int argc, char **argv) { return recover_command(argc, argv); }
