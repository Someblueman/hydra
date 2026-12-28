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

static json_object *unreadable(void) {
    return plan_failure("epic", "epic_not_found", "there is no such epic, or its records are damaged", "see hydra epic list");
}

static bool write_text(const char *directory, const char *name, const char *text) {
    char path[F_PATH];
    return !f_path(path, sizeof(path), directory, name) && !f_write(path, text, strlen(text), true);
}

static void forget(const char *directory, const char *name) {
    char path[F_PATH];
    if (!f_path(path, sizeof(path), directory, name)) (void)unlink(path);
}

/* epic-kind <epic.json> <part>: plan, open or milestone. */
static json_object *kind_command(int argc, char **argv) {
    json_object *epic = argc == 3 ? plan_read(argv[1]) : NULL, *part = plan_find(f_field(epic, "parts"), argc == 3 ? argv[2] : NULL);
    if (!part) { json_object_put(epic); return unreadable(); }
    puts(f_field(part, "plan") ? "plan" : json_object_get_boolean(f_field(part, "milestone")) ? "milestone" : "open");
    json_object_put(epic);
    return NULL;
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

/* epic-review-prompt <project> <epic> <document> <worktree> <part>: the first
 * instruction of the agent that reviews the epic at a milestone. */
static json_object *prompt_command(int argc, char **argv) {
    struct epic epic;
    struct hydra_text out = {0};
    char directory[F_PATH], *text;
    int at;
    if (argc != 6 || !epic_load(&epic, argv[1], argv[2], argv[3], argv[4])) return unreadable();
    at = plan_index(epic.parts, argv[5]);
    if (at < 0 || !epic.part[at].milestone || f_format(directory, sizeof(directory), "%s/epics/%s", argv[1], argv[2])) { epic_free(&epic); return unreadable(); }
    hydra_text_format(&out, "You review the epic %s at its milestone %s. The goal of the whole epic: %s\n"
                      "What this milestone asks: %s\n\n", epic.id, epic.part[at].id, epic.goal, epic.part[at].objective);
    criteria_lines(&out, &epic);
    part_lines(&out, &epic, (size_t)at);
    epic_notes_add(&out, epic.document, directory, epic.part[at].id);
    hydra_text_format(&out, "\nThis worktree is the epic's branch as it is now. Read the code and what the parts left, and run the checks you need. "
                      "Judge whether the work so far leads to the goal, and whether the parts that are not done still fit what was built. "
                      "Change no file, commit nothing, and do not repair what you find: you only judge. Do not ask the user.\n"
                      "End with exactly one command:\n"
                      "  hydra epic steer %s --on-course \"<what holds, and what the parts that follow must know, in a few sentences>\" --epic %s\n"
                      "  hydra epic steer %s --off-course \"<what is wrong, and which parts should change and how>\" --epic %s\n"
                      "On course lets the parts that need this milestone start, and they hear what you wrote. Off course holds them until the user decided. "
                      "Say off course only for something that the remaining parts as they are would not put right.",
                      epic.part[at].id, epic.id, epic.part[at].id, epic.id);
    text = hydra_text_take(&out);
    if (text) puts(text);
    free(text); epic_free(&epic);
    return text ? NULL : unreadable();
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

/* Whether the approved epic at directory has that milestone; sets own to its
 * records. */
static bool milestone_at(const char *directory, const char *id, char own[F_PATH]) {
    char document[F_PATH];
    json_object *epic = !f_path(document, sizeof(document), directory, "approved.json") ? plan_read(document) : NULL;
    bool found = json_object_get_boolean(f_field(plan_find(f_field(epic, "parts"), id), "milestone"));
    json_object_put(epic);
    return found && !f_format(own, F_PATH, "%s/parts/%s", directory, id) && !f_mkdirs(own);
}

/* epic-steer <epic-dir> <part> on|off <text>: the verdict of a review. */
static json_object *steer_command(int argc, char **argv) {
    char own[F_PATH], *text = argc == 5 ? strdup(argv[4]) : NULL;
    bool on = argc == 5 && !strcmp(argv[3], "on"), written;
    if (!text || !text[0] || strlen(text) > STEER_TEXT || (!on && strcmp(argv[3], "off"))) {
        free(text);
        return plan_failure("epic", "invalid_arguments", "a verdict is --on-course or --off-course with 1 to 2000 bytes of text", "run hydra epic --help");
    }
    if (!milestone_at(argv[1], argv[2], own)) {
        free(text);
        return plan_failure("epic", "not_a_milestone", "this part is not a milestone of the epic", "see hydra epic status");
    }
    plan_clean(text, false);
    written = keep_verdict(own, argv[2], on, text);
    free(text);
    return written ? NULL : unreadable();
}

json_object *epic_steer_cli(int argc, char **argv) {
    if (!strcmp(argv[0], "epic-kind")) return kind_command(argc, argv);
    if (!strcmp(argv[0], "epic-review-prompt")) return prompt_command(argc, argv);
    return steer_command(argc, argv);
}
