#define _POSIX_C_SOURCE 200809L
#include "fleet/plan/epic.h"
#include "fleet/support/files.h"
#include "hydra_text.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Milestones. A part with "milestone" has no plan: when the parts it needs
 * are on the epic's branch, an agent reviews whether the work so far leads to
 * the goal and whether the parts that remain still fit. Its verdict is one
 * command. "On course" makes the milestone done, and what the agent wrote is
 * its handoff, which the parts that need it hear. "Off course" stops the parts
 * that need the milestone until the user decides; the rest of the epic goes on. */
#define STEER_TEXT 2000U

static bool write_text(const char *directory, const char *name, const char *text) {
    char path[F_PATH];
    return !f_path(path, sizeof(path), directory, name) && !f_write(path, text, strlen(text), true);
}

static void forget(const char *directory, const char *name) {
    char path[F_PATH];
    if (!f_path(path, sizeof(path), directory, name)) (void)unlink(path);
}

static void criteria_lines(struct hydra_text *out, const struct epic *epic) {
    static const char *const verdicts[] = {"not measured yet", "passes", "fails"};
    if (!epic->criteria) return;
    hydra_text_format(out, "The goal is measured by these criteria, as last measured on commit %s%s:\n", epic->measured[0] ? epic->measured : "none",
                      epic->current ? ", where the branch is now" : "");
    for (size_t i = 0; i < epic->criteria; i++)
        hydra_text_format(out, "- %s (%s): %.400s\n", epic->criterion[i].id, verdicts[epic->criterion[i].verdict], epic->criterion[i].text);
}

static void part_lines(struct hydra_text *out, const struct epic *epic, size_t at) {
    hydra_text_add(out, "The parts of the epic:\n");
    for (size_t i = 0; i < epic->count; i++) {
        const struct epic_part *part = &epic->part[epic->order[i]];
        if (epic->order[i] != at) hydra_text_format(out, "- %s (%s): %.300s\n", part->id, part->state == EPIC_DONE ? "done, and in this worktree" : epic_state_name(part->state), part->objective);
    }
}

char *epic_reviewer_prompt(const struct epic *epic, size_t at) {
    struct hydra_text out = {0};
    hydra_text_format(&out, "You review the epic %s at its milestone %s. The goal of the whole epic: %s\n"
                      "What this milestone asks: %s\n\n", epic->id, epic->part[at].id, epic->goal, epic->part[at].objective);
    criteria_lines(&out, epic);
    part_lines(&out, epic, at);
    epic_notes_add(&out, epic->document, epic->directory, epic->part[at].id);
    hydra_text_format(&out, "\nThis worktree is the epic's branch as it is now. Read the code and what the parts left, and run the checks you need. "
                      "Judge whether the work so far leads to the goal, and whether the parts that are not done still fit what was built. "
                      "Change no file, commit nothing, and do not repair what you find: you only judge. Do not ask the user.\n"
                      "End with exactly one command:\n"
                      "  hydra epic steer %s --on-course \"<what holds, and what the parts that follow must know, in a few sentences>\" --epic %s\n"
                      "  hydra epic steer %s --off-course \"<what is wrong, and which parts should change and how>\" --epic %s\n"
                      "On course lets the parts that need this milestone start, and they hear what you wrote. Off course holds them until the user decided. "
                      "Say off course only for something that the remaining parts as they are would not put right.",
                      epic->part[at].id, epic->id, epic->part[at].id, epic->id);
    return hydra_text_take(&out);
}

/* Keeps a verdict in the records of the milestone at own. */
static bool keep_verdict(const char *own, const char *id, bool on, const char *text) {
    struct hydra_text out = {0};
    char when[32], *note;
    bool written = false;
    if (on) hydra_text_format(&out, "The review at the milestone %s found the epic on course:\n%s\n", id, text);
    else hydra_text_format(&out, "the review at this milestone found the epic off course: %.900s", text);
    if (!(note = hydra_text_take(&out))) return false;
    if (!on) written = write_text(own, "problem", note) && write_text(own, "review", text);
    else if (!f_format(when, sizeof(when), "%ld", (long)time(NULL))) {
        written = write_text(own, "handoff", note) && write_text(own, "done", when);
        if (written) forget(own, "problem");
    }
    free(note);
    return written;
}

const char *epic_steer(const char *directory, const char *part, bool on, const char *verdict) {
    char own[F_PATH], *text; bool written;
    if (!verdict[0] || strlen(verdict) > STEER_TEXT) return "a verdict is --on-course or --off-course with 1 to 2000 bytes of text";
    if (!(text = strdup(verdict))) return "the verdict could not be written";
    plan_clean(text, false);
    written = !f_format(own, sizeof(own), "%s/parts/%s", directory, part) && !f_mkdirs(own) && keep_verdict(own, part, on, text);
    free(text);
    return written ? NULL : "the verdict could not be written";
}
