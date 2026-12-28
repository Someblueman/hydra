#include "fleet/worktree/worktree.h"
#include "fleet/state/heads.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Everything created at this time or before has expired. */
struct policy { long long before; };
static bool number(const char *text) { return *text && strspn(text, "0123456789") == strlen(text); }
static bool expired(const struct policy *policy, const char *archive) {
    char *created = f_record_text(archive, "created-at"); bool old = created && number(created) && strtoll(created, NULL, 10) <= policy->before;
    free(created);
    return old;
}

/* Visits the expired directories in one directory of a head; false when a
 * visit fails. */
typedef bool visitor(const char *archive, void *context);
static bool visit_parent(const struct policy *policy, const char *parent, visitor *visit, void *context) {
    char archive[F_PATH]; struct f_names names; bool good = f_names_load(&names, parent, "");
    for (size_t i = 0; good && i < names.count; i++)
        if (f_record_directory(parent, names.names[i]) && !f_path(archive, sizeof(archive), parent, names.names[i]) && expired(policy, archive))
            good = visit(archive, context);
    f_names_free(&names);
    return good;
}
/* The context packs of a head, then each kind of archive. */
static bool visit_head(const struct policy *policy, const char *head, visitor *visit, void *context) {
    char parent[F_PATH], archives[F_PATH]; struct f_names kinds; bool good;
    if (f_path(parent, sizeof(parent), head, "context-packs") || f_path(archives, sizeof(archives), head, "archives")) return false;
    if (!visit_parent(policy, parent, visit, context) || !f_names_load(&kinds, archives, "")) return false;
    good = true;
    for (size_t i = 0; good && i < kinds.count; i++)
        good = !f_path(parent, sizeof(parent), archives, kinds.names[i]) && visit_parent(policy, parent, visit, context);
    f_names_free(&kinds);
    return good;
}

static bool print_one(const char *archive, void *context) { (void)context; printf("would-remove-archive\t%s\n", archive); return true; }
static bool found(const char *archive, void *context) { (void)archive; *(bool *)context = true; return false; }
/* Deletes the ref that keeps what the bundle of a land or sync builds on
 * (integration_bundle in lib/integration.sh); true when there is none. */
static bool unpinned(const char *archive) {
    char ref[160]; const char *run = strrchr(archive, '/') + 1; struct f_capture cap = {0}; bool done;
    char *argv[] = {(char *)"git", (char *)"update-ref", (char *)"-d", ref, NULL};
    if (!f_valid_id(run, "run_")) return true;
    if (f_format(ref, sizeof(ref), "refs/hydra/archive/%s", run)) return false;
    done = !f_run(argv, NULL, 0, 30, &cap) && !cap.status;
    f_capture_free(&cap);
    return done;
}
/* The ref goes first: without its archive nobody would find it again, and it
 * keeps commits that the user may want gone. */
static bool remove_one(const char *archive, void *context) {
    if (f_stopped) return false;
    if (unpinned(archive) && !f_remove_tree(archive)) printf("removed-archive\t%s\n", archive);
    else { fprintf(stderr, "Error: cannot remove %s\n", archive); *(bool *)context = false; }
    return true;
}
/* What the scan found may have been replaced or removed since, so the head is
 * read again under its locks. */
static bool remove_expired(const struct policy *policy, const char *head, const char *id) {
    char packs[F_PATH], archives[F_PATH]; bool removed = false;
    if (f_format(packs, sizeof(packs), "context_%s", id) || f_format(archives, sizeof(archives), "integration_%s", id)) return false;
    if (!f_lock(packs, "context archive GC")) return false;
    if (f_lock(archives, "integration archive GC")) {
        removed = true;
        if (!visit_head(policy, head, remove_one, &removed)) removed = false;
        f_unlock(archives);
    }
    f_unlock(packs);
    return removed;
}
static bool has_expired(const struct policy *policy, const char *head) {
    bool any = false;
    (void)visit_head(policy, head, found, &any);
    return any;
}
static int print_expired(const struct policy *policy, const char *directory, const struct f_names *heads) {
    char head[F_PATH]; int status = 0;
    for (size_t i = 0; i < heads->count; i++)
        if (f_path(head, sizeof(head), directory, heads->names[i]) || !visit_head(policy, head, print_one, NULL)) status = 1;
    return status;
}
/* Looks at every head before the first deletion, so that a head whose lock is
 * held for long holds up no look at the others. */
static int apply(const struct policy *policy, const char *directory, const struct f_names *heads) {
    char head[F_PATH]; bool *old = calloc(heads->count ? heads->count : 1U, sizeof(*old)), good = old != NULL;
    for (size_t i = 0; old && i < heads->count; i++) old[i] = !f_path(head, sizeof(head), directory, heads->names[i]) && has_expired(policy, head);
    for (size_t i = 0; good && i < heads->count; i++)
        if (old[i]) good = !f_path(head, sizeof(head), directory, heads->names[i]) && remove_expired(policy, head, heads->names[i]);
    free(old);
    return f_stopped ? 128 + (int)f_stopped : good ? 0 : 1;
}
int gc_archives_command(int argc, char **argv) {
    char project[64], directory[F_PATH], heads[F_PATH]; struct f_names names; struct policy policy; long long days; int status;
    if (argc != 2 || !number(argv[1])) return 1;
    days = strlen(argv[1]) > 9 ? 999999999LL : strtoll(argv[1], NULL, 10);
    policy = (struct policy){(long long)time(NULL) - days * 86400LL};
    if (!f_project_directory(directory, project) || f_path(heads, sizeof(heads), directory, "heads") || !f_names_load(&names, heads, "head_")) return 1;
    status = strcmp(argv[0], "1") ? print_expired(&policy, heads, &names) : apply(&policy, heads, &names);
    f_names_free(&names);
    return status;
}
