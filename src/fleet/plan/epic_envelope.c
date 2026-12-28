#define _POSIX_C_SOURCE 200809L
#include "fleet/plan/epic.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Plans that start without the user. A part without a plan stops the epic
 * until the user approved the plan its agent wrote. With hydra epic approve
 * --plans <n> the user allows up to n such plans to start alone, as long as
 * each passes the plan policy the epic was approved under and the project's
 * policy as it is now, and sends nothing
 * away from this computer's repository. Records: <epic>/plans is that number,
 * <epic>/alone how many started so, parts/<part>/alone the draft that did, and
 * parts/<part>/held the draft that may not and why. */

static long number_in(const char *directory, const char *name) {
    char *line = f_read_line(directory, name, 32), *end = NULL;
    long value = line && line[0] ? strtol(line, &end, 10) : 0;
    if (!end || *end || value < 0) value = 0;
    free(line);
    return value;
}

static bool write_text(const char *directory, const char *name, const char *text) {
    char path[F_PATH];
    return !f_path(path, sizeof(path), directory, name) && !f_write(path, text, strlen(text), true);
}

long epic_plans_allowed(const char *directory) {
    long allowed = number_in(directory, "plans");
    return allowed > (long)EPIC_PARTS ? (long)EPIC_PARTS : allowed;
}

long epic_plans_left(const char *directory) {
    long left = epic_plans_allowed(directory) - number_in(directory, "alone");
    return left > 0 ? left : 0;
}

/* Why a draft may not start without the user; NULL when it may. */
static const char *outside(json_object *draft) {
    json_object *steps = f_field(draft, "steps");
    const char *form = f_string(draft, "plan");
    if (!form || strcmp(form, "simple-1") || !plan_list(steps, 1, PLAN_STEPS)) return "it is not in the short form";
    for (size_t i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i);
        if (f_field(step, "push") || f_field(step, "checks") || f_field(step, "pull_request")) return "it would push to origin";
    }
    return NULL;
}

void epic_held(const char *own, const char *planning, char *out, size_t size) {
    char draft[F_PATH], digest[65], *line = f_read_line(own, "held", 512), *why;
    out[0] = '\0';
    if (line && (why = strchr(line, '\t')) && !f_path(draft, sizeof(draft), planning, "draft.json") && !f_hash(draft, digest)) {
        *why++ = '\0';
        if (strcmp(line, digest) || f_copy(out, size, why)) out[0] = '\0';
    }
    free(line);
}

/* Says once for each draft why it waits for the user. */
static void hold(const char *own, const char *digest, const char *why) {
    char text[400], *before = f_read_line(own, "held", 512);
    if (!f_format(text, sizeof(text), "%s\t%s", digest, why) && (!before || strcmp(before, text)) && !f_mkdirs(own) && write_text(own, "held", text))
        printf("held\t%s\n", why);
    free(before);
}

/* Prints that the draft may start, and the computer it names; "-" for this one
 * or none. A reason it was held back for earlier holds no longer. */
static void start(const char *own, json_object *draft) {
    const char *host = f_string(draft, "host");
    char held[F_PATH];
    if (!f_path(held, sizeof(held), own, "held")) (void)unlink(held);
    printf("start\t%s\n", host && strcmp(host, "local") ? host : "-");
}

/* epic-alone <epic-dir> <part> <draft.json> <compiled.json|->: whether the
 * plan a part's agent published may start without the user. Prints "start"
 * and the computer the plan names, or "held" and why the first time that draft is held back, or nothing.
 * Without a compiled plan the draft did not pass the plan policy. */
static json_object *alone_command(int argc, char **argv) {
    char own[F_PATH], digest[65];
    json_object *draft = argc == 5 ? plan_read(argv[3]) : NULL;
    const char *why;
    if (!draft || !plan_id(argv[2]) || f_format(own, sizeof(own), "%s/parts/%s", argv[1], argv[2]) || f_hash(argv[3], digest)) {
        json_object_put(draft);
        return plan_failure("epic", "invalid_arguments", "use epic-alone <epic-dir> <part> <draft.json> <compiled.json|->", "run hydra epic --help");
    }
    if (epic_plans_allowed(argv[1])) {
        why = !strcmp(argv[4], "-") ? "it does not pass the plan policy the epic was approved under" : outside(draft);
        if (!why && !epic_plans_left(argv[1])) why = "the plans you let start without you are used up";
        if (why) hold(own, digest, why);
        else start(own, draft);
    }
    json_object_put(draft);
    return NULL;
}

/* epic-alone-took <epic-dir> <part> <draft.json>: counts a plan that started
 * without the user. */
static json_object *took_command(int argc, char **argv) {
    char own[F_PATH], digest[65], count[32], held[F_PATH];
    bool counted = argc == 4 && plan_id(argv[2]) && !f_format(own, sizeof(own), "%s/parts/%s", argv[1], argv[2]) && !f_hash(argv[3], digest) && !f_mkdirs(own);
    counted = counted && !f_format(count, sizeof(count), "%ld", number_in(argv[1], "alone") + 1);
    if (!counted || !write_text(own, "alone", digest) || !write_text(argv[1], "alone", count))
        return plan_failure("epic", "record_failed", "the plan that started alone could not be counted", "see hydra epic status");
    if (!f_path(held, sizeof(held), own, "held")) (void)unlink(held);
    return NULL;
}

json_object *epic_envelope_cli(int argc, char **argv) {
    return !strcmp(argv[0], "epic-alone") ? alone_command(argc, argv) : took_command(argc, argv);
}
