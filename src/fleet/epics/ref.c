#define _XOPEN_SOURCE 700
#include "fleet/epics/epics.h"
#include "fleet/launch/launch.h"
#include "fleet/messages/messages.h"
#include "fleet/state/locks.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define LOCK_TRIES 4800L

bool epic_ref_to(struct epic_ref *ref, const struct f_caller *by, const char *id) {
    ref->by = *by;
    return *id && strspn(id, "abcdefghijklmnopqrstuvwxyz0123456789_-") == strlen(id) && !f_copy(ref->id, sizeof(ref->id), id) &&
        !f_format(ref->directory, F_PATH, "%s/epics/%s", by->records, id);
}
bool epic_has(const struct epic_ref *ref, const char *name) { return f_record_file(ref->directory, name); }
void epic_forget(const char *directory, const char *name) {
    char path[F_PATH];
    if (!f_path(path, sizeof(path), directory, name)) (void)unlink(path);
}
static bool named(struct epic_ref *ref, const char *id) {
    const struct f_caller by = ref->by;
    return (epic_ref_to(ref, &by, id) && epic_has(ref, "draft.json") && !epic_has(ref, "removed")) || f_say_no(&by, "epic_not_found", "see hydra epic list", "no epic named %s", id);
}
static bool only_one(struct epic_ref *ref) {
    const struct f_caller by = ref->by; struct f_names names; struct hydra_text open = {0}; char epics[F_PATH], one[128] = "", *text; size_t count = 0;
    if (f_path(epics, sizeof(epics), by.records, "epics") || !f_names_load(&names, epics, "")) return f_say_failed(&by);
    for (size_t i = 0; i < names.count; i++) {
        if (!epic_ref_to(ref, &by, names.names[i]) || !epic_has(ref, "draft.json") || epic_has(ref, "landed") || epic_has(ref, "removed")) continue;
        hydra_text_format(&open, " %s", ref->id);
        if (!count++) (void)f_copy(one, sizeof(one), ref->id);
    }
    f_names_free(&names);
    text = hydra_text_take(&open);
    if (!count) (void)f_say_no(&by, "no_epic", "start one with hydra epic new <goal>", "there is no open epic");
    else if (count > 1) (void)f_say_no(&by, "ambiguous_epic", "name one", "several epics are open:%s", text ? text : "");
    free(text);
    return count == 1 && epic_ref_to(ref, &by, one);
}
bool epic_meant(struct epic_ref *ref, const char *id) { return f_caller_project(&ref->by) && (*id ? named(ref, id) : only_one(ref)); }
bool epic_outer(const struct epic_ref *ref, struct epic_outer *outer) {
    char line[sizeof(*outer)], *tab;
    *outer = (struct epic_outer){0};
    f_record_copy(ref->directory, "parent", line, sizeof(line));
    if (!(tab = strchr(line, '\t'))) return false;
    *tab = '\0';
    return !f_copy(outer->id, sizeof(outer->id), line) && !f_copy(outer->part, sizeof(outer->part), tab + 1);
}

/* --- where it is --- */

bool epic_checkout(const struct f_caller *by, char root[F_PATH]) {
    if (*by->repository && f_record_directory(by->repository, ".")) return !f_copy(root, F_PATH, by->repository);
    return f_project_checkout(root);
}
bool epic_tree(const struct epic_ref *ref, char tree[F_PATH]) {
    char head[64], directory[F_PATH];
    f_record_copy(ref->directory, "head", head, sizeof(head));
    if (!*head || f_format(directory, sizeof(directory), "%s/heads/%s", ref->by.records, head)) return false;
    f_record_copy(directory, "worktree", tree, F_PATH);
    return *tree && f_record_directory(tree, ".");
}
bool epic_tree_missing(const struct epic_ref *ref) {
    char next[160];
    if (f_format(next, sizeof(next), "bring it back with hydra resume %s-epic", ref->id)) *next = '\0';
    return f_say_no(&ref->by, "worktree_missing", next, "the worktree of the epic %s is not available", ref->id);
}
bool epic_approved(const struct epic_ref *ref) {
    char next[160];
    if (epic_has(ref, "approved.json")) return true;
    if (f_format(next, sizeof(next), "hydra epic approve %s", ref->id)) *next = '\0';
    return f_say_no(&ref->by, "not_approved", next, "this epic is not approved yet");
}
bool epic_open(const struct epic_ref *ref, struct epic *epic) {
    char tree[F_PATH];
    if (!epic_tree(ref, tree) && !epic_checkout(&ref->by, tree)) return false;
    if (epic_load(epic, ref->by.records, ref->id, epic_has(ref, "approved.json") ? "approved.json" : "draft.json", tree)) return true;
    epic_free(epic);
    return f_say_no(&ref->by, "epic_not_found", "see hydra epic list", "the records of the epic %s are damaged", ref->id);
}

bool epic_policy(const struct epic_ref *ref, const char *output) {
    char owner[64], head[F_PATH];
    f_record_copy(ref->directory, "owner", owner, sizeof(owner));
    return !f_format(head, sizeof(head), "%s/heads/%s", ref->by.records, owner) && plan_head_policy(head, output, false);
}

/* --- its parts --- */

char *epic_parts_where(const struct epic *epic, bool (*pick)(const struct epic_part *part)) {
    struct hydra_text text = {0};
    for (size_t i = 0; i < epic->count; i++) {
        const struct epic_part *part = &epic->part[epic->order[i]];
        if (pick(part)) hydra_text_format(&text, "%s%s", text.length ? ", " : "", part->id);
    }
    return hydra_text_take(&text);
}
bool epic_part_unfinished(const struct epic_part *part) { return part->state != EPIC_DONE; }
bool epic_part_running(const struct epic_part *part) { return part->state == EPIC_RUNNING || part->state == EPIC_ASKING; }

/* --- the lock, and whom to tell --- */

static bool lock_name(const struct epic_ref *ref, char name[256]) { return !f_format(name, 256, "epic_%s_%s", ref->by.project, ref->id); }
bool epic_lock(const struct epic_ref *ref, const char *what) {
    char name[256];
    return (lock_name(ref, name) && f_lock_tries(name, what, LOCK_TRIES)) ||
        f_say_no(&ref->by, "busy", "try again in a moment", "the epic %s is being worked on by another process", ref->id);
}
void epic_unlock(const struct epic_ref *ref) {
    char name[256];
    if (lock_name(ref, name)) f_unlock(name);
}
void epic_tell_owner(const struct epic_ref *ref, const char *format, ...) {
    char owner[64], head[F_PATH], branch[512], id[MESSAGE_ID], *text; struct hydra_text words = {0}; va_list values;
    f_record_copy(ref->directory, "owner", owner, sizeof(owner));
    if (!*owner || f_format(head, sizeof(head), "%s/heads/%s", ref->by.records, owner)) return;
    f_record_copy(head, "branch", branch, sizeof(branch));
    va_start(values, format); hydra_text_values(&words, format, values); va_end(values);
    /* The head may be gone: the user sees the same in hydra epic status. */
    if ((text = hydra_text_take(&words)) && *branch) (void)message_send(&(struct message_draft){branch, text, "hydra", "note", "inbox"}, id);
    free(text);
}

/* --- words --- */

bool epic_misused(const struct f_caller *by, const char *format, ...) {
    struct hydra_text words = {0}; va_list values; char *text, next[64];
    va_start(values, format); hydra_text_values(&words, format, values); va_end(values);
    text = hydra_text_take(&words);
    if (f_format(next, sizeof(next), "run hydra %s --help", by->command)) *next = '\0';
    (void)f_say_no(by, "invalid_input", next, "%s", text ? text : "it cannot be used so");
    free(text);
    return false;
}
static bool take_option(const struct f_caller *by, const struct f_option *option, int argc, char **argv, int *at) {
    while (option->name && strcmp(option->name, argv[*at])) option++;
    if (!option->name) return epic_misused(by, "unknown option '%s'", argv[*at]);
    if (option->flag) { *option->flag = true; return true; }
    if (++*at == argc) return epic_misused(by, "%s needs a value", option->name);
    *option->text = argv[*at];
    return true;
}
bool epic_words(const struct f_caller *by, const struct epic_words *take, int argc, char **argv) {
    size_t count = 0;
    for (int i = 0; i < argc; i++) {
        if (argv[i][0] == '-') { if (!take_option(by, take->options, argc, argv, &i)) return false; }
        else if (count == take->count) return epic_misused(by, "%s", take->extra);
        else take->words[count++] = argv[i];
    }
    return true;
}
