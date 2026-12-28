#define _XOPEN_SOURCE 700
#include "fleet/upkeep/upkeep.h"
#include "fleet/head/head.h"
#include "fleet/state/locks.h"
#include "fleet/support/caller.h"
#include "fleet/support/process.h"
#include "fleet/worktree/leftover.h"
#include <stdarg.h>
#include <stdlib.h>
#include <unistd.h>

/* --- how doctor and cleanup report --- */

static void say(const char *mark, const char *format, va_list values) {
    fputs(mark, stdout); (void)vprintf(format, values); putchar('\n');
}
void say_ok(const char *format, ...) { va_list values; va_start(values, format); say("  [OK] ", format, values); va_end(values); }
void say_note(const char *format, ...) { va_list values; va_start(values, format); say("  [INFO] ", format, values); va_end(values); }
void say_warning(const char *format, ...) { va_list values; va_start(values, format); say("  [WARN] ", format, values); va_end(values); }
void say_failure(const char *format, ...) { va_list values; va_start(values, format); say("  [FAIL] ", format, values); va_end(values); }
void say_next(const char *format, ...) { va_list values; va_start(values, format); say("         Next: ", format, values); va_end(values); }

/* --- what is cleaned --- */

static size_t clean_locks(void) {
    struct f_names locks; size_t cleaned = 0;
    puts("Cleaning stale locks...");
    if (locks_stale(&locks)) for (size_t i = 0; i < locks.count; i++) cleaned += f_lock_break(locks.names[i]);
    f_names_free(&locks);
    say_note("Cleaned %zu stale lock(s)", cleaned);
    return cleaned;
}
static size_t clean_heads(void) {
    struct f_heads heads; size_t cleaned = 0;
    puts("\nCleaning dead head records...");
    if (f_heads_load(&heads)) for (size_t i = 0; i < heads.count && !f_stopped; i++) if (f_head_listed(&heads.rows[i])) cleaned += head_end_lost(heads.rows[i].branch);
    f_heads_free(&heads);
    if (cleaned) printf("  Marked %zu dead head(s) stopped\n", cleaned);
    say_note("Cleaned %zu dead head record(s)", cleaned);
    return cleaned;
}

/* --- leftover worktrees --- */

struct cleanup { struct f_caller by; bool automatic, dirty; };
static size_t offer(struct leftovers *left, const struct cleanup *cleanup) {
    char *summary; size_t dirty = 0;
    leftovers_measure(left);
    summary = leftovers_summary(left);
    printf("Found %s\nThese are the worktrees 'hydra gc --policy orphaned --dry-run' reports:\n", summary ? summary : "leftover worktrees");
    free(summary);
    for (size_t i = 0; i < left->count; i++) { leftover_print(&left->rows[i], "  "); dirty += left->rows[i].dirty; }
    puts("Removing a leftover worktree deletes its directory only; branches are kept.");
    if (!dirty || cleanup->dirty) return left->count;
    puts("Worktrees with uncommitted changes are kept; pass --include-dirty to remove them too.");
    return left->count - dirty;
}
static bool agreed(const struct cleanup *cleanup, size_t count) {
    if (cleanup->automatic) { say_warning("Leftover worktrees were not removed (run 'hydra cleanup' or 'hydra gc --policy orphaned --apply')"); return false; }
    if (!count) return false;
    if (!isatty(STDIN_FILENO) || unattended()) { say_warning("Run interactively, or run 'hydra gc --policy orphaned --apply', to remove them"); return false; }
    printf("\nRemove %zu leftover worktree(s)? Branches are kept. [y/N] ", count); (void)fflush(stdout);
    if (f_answered_yes()) return true;
    puts("Skipped leftover worktree cleanup");
    return false;
}
static size_t clean_worktrees(struct cleanup *cleanup) {
    struct leftovers left; struct gc gc = {.apply = true, .dirty = cleanup->dirty, .only = "", .before = "  "}; size_t count = 0;
    puts("\nChecking for leftover worktrees from removed tasks...");
    if (leftovers_load(&left) && left.count) count = left.count;
    if (!count) say_ok("No leftover worktrees found");
    else if (agreed(cleanup, offer(&left, cleanup)) && f_caller_project(&cleanup->by)) {
        if (gc_leftovers(&cleanup->by, &gc)) say_note("Removed %zu leftover worktree(s); branches are kept", gc.removed);
        else say_warning("Some leftover worktrees were not removed; see the rows above");
    }
    leftovers_free(&left);
    return gc.removed;
}

int cleanup_command(int argc, char **argv) {
    struct cleanup cleanup = {.by = {.command = "cleanup"}}; size_t cleaned;
    const struct f_option options[] = {{.name = "--auto", .flag = &cleanup.automatic}, {.name = "--include-dirty", .flag = &cleanup.dirty}, {.name = NULL}};
    if (!f_options(&cleanup.by, options, argc, argv)) return 1;
    puts("Hydra Cleanup\n=============\n");
    cleaned = clean_locks();
    cleaned += clean_heads();
    if (!f_stopped) cleaned += clean_worktrees(&cleanup);
    if (f_stopped) return 128 + (int)f_stopped;
    printf("\nCleanup complete. Total items cleaned: %zu\n", cleaned);
    return 0;
}
