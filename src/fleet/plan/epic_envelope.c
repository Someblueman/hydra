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

/* Whether it was not said before that this draft waits for the user. */
static bool hold(const char *own, const char *digest, const char *why) {
    char text[400], *before = f_read_line(own, "held", 512);
    bool new = !f_format(text, sizeof(text), "%s\t%s", digest, why) && (!before || strcmp(before, text)) && !f_mkdirs(own) && write_text(own, "held", text);
    free(before);
    return new;
}
static void let_go(const char *own) {
    char held[F_PATH];
    if (!f_path(held, sizeof(held), own, "held")) (void)unlink(held);
}

enum epic_alone epic_alone(const char *directory, const char *part, const char *file, bool passes, const char **why) {
    char own[F_PATH], digest[65]; json_object *draft = plan_read(file);
    *why = NULL;
    if (!draft || f_format(own, sizeof(own), "%s/parts/%s", directory, part) || f_hash(file, digest) || !epic_plans_allowed(directory)) { json_object_put(draft); return EPIC_ALONE_NOT; }
    *why = !passes ? "it does not pass the plan policy the epic was approved under" : outside(draft);
    if (!*why && !epic_plans_left(directory)) *why = "the plans you let start without you are used up";
    json_object_put(draft);
    if (*why) return hold(own, digest, *why) ? EPIC_ALONE_HELD : EPIC_ALONE_NOT;
    let_go(own);
    return EPIC_ALONE_STARTS;
}

bool epic_alone_took(const char *directory, const char *part, const char *file) {
    char own[F_PATH], digest[65], count[32];
    if (f_format(own, sizeof(own), "%s/parts/%s", directory, part) || f_hash(file, digest) || f_mkdirs(own) || f_format(count, sizeof(count), "%ld", number_in(directory, "alone") + 1)) return false;
    if (!write_text(own, "alone", digest) || !write_text(directory, "alone", count)) return false;
    let_go(own);
    return true;
}
