#define _XOPEN_SOURCE 700
#include "fleet/head/head.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

struct wish { const char *branch, *group; bool all, preview, force; struct removal how; };

/* --- the words --- */

/* The help of the command is still the shell's. Always false. */
static bool HYDRA_PRINTF(1, 2) misused(const char *format, ...) {
    va_list values; pid_t pid;
    fputs("Error: ", stderr);
    va_start(values, format); (void)vfprintf(stderr, format, values); va_end(values);
    fputc('\n', stderr); (void)fflush(stdout);
    if (!(pid = fork())) {
        if (dup2(STDERR_FILENO, STDOUT_FILENO) >= 0) execlp(f_hydra, f_hydra, "kill", "--help", (char *)NULL);
        _exit(127);
    }
    while (pid > 0 && waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
    return false;
}
static bool wrong(const char *what, const char *value) { fprintf(stderr, "Error: %s%s%s%s\n", what, *value ? " '" : "", value, *value ? "'" : ""); return false; }
static bool take_flag(struct wish *w, const char *word) {
    if (!strcmp(word, "--all")) return w->all = true;
    if (!strcmp(word, "--dry-run")) return w->preview = true;
    if (!strcmp(word, "--force")) return w->force = true;
    if (strcmp(word, "--protect-untracked")) return false;
    w->how.untracked = TREE_PROTECT;
    return true;
}
static bool take_group(struct wish *w, const char *word, const char *value) {
    if (w->group) return misused("Cannot specify more than one group");
    if (!value) return misused("%s requires a group name", word);
    if (!*value || *value == '-') return misused("--group requires a group name");
    w->group = value;
    return true;
}
static bool take_transcript(struct wish *w, const char *value) {
    if (!value) return wrong("--transcript requires none, redacted, or full", "");
    if (!f_listed((const char *const[]){"none", "redacted", "full", NULL}, value)) return wrong("invalid transcript policy", value);
    w->how.transcript = value;
    return true;
}
/* An option with a value; *taken is false for any other word. */
static bool take_option(struct wish *w, const char *word, const char *value, bool *taken) {
    *taken = true;
    if (!strcmp(word, "--transcript")) return take_transcript(w, value);
    if (!strcmp(word, "--group") || !strcmp(word, "-g")) return take_group(w, word, value);
    *taken = false;
    return true;
}
static bool take_branch(struct wish *w, const char *word) {
    if (*word == '-') return misused("Unknown option '%s'", word);
    if (w->branch) return misused("Too many arguments");
    w->branch = word;
    return true;
}
static bool agree(const struct wish *w) {
    if (w->all && w->branch) return misused("Cannot specify both branch name and --all");
    if (w->group && w->branch) return misused("Cannot specify both branch name and --group");
    if (w->group && w->all) return misused("Cannot specify both --all and --group");
    return w->all || w->group || (w->branch && *w->branch) || misused("Branch name required");
}
static bool read_words(struct wish *w, int argc, char **argv) {
    for (int i = 0; i < argc; i++) {
        bool taken;
        if (take_flag(w, argv[i])) continue;
        if (!take_option(w, argv[i], i + 1 < argc ? argv[i + 1] : NULL, &taken)) return false;
        if (taken) i++;
        else if (!take_branch(w, argv[i])) return false;
    }
    return agree(w);
}

/* --- the heads --- */

struct chosen { struct f_heads heads; bool *is; size_t count; };
static bool fits(const struct wish *w, const struct f_head_row *row) {
    if (!f_head_listed(row)) return false;
    if (w->group) return f_record_is(row->head.directory, "group", w->group);
    return w->all || !strcmp(row->branch, w->branch);
}
static bool choose(struct chosen *chosen, const struct wish *w) {
    *chosen = (struct chosen){0};
    (void)!f_heads_load(&chosen->heads);
    if (!(chosen->is = calloc(chosen->heads.count + 1, sizeof(*chosen->is)))) return false;
    for (size_t i = 0; i < chosen->heads.count; i++) if ((chosen->is[i] = fits(w, &chosen->heads.rows[i]))) chosen->count++;
    return true;
}
static char *session_of(const struct f_head *head) { return f_head_field(head, "session"); }
static size_t remove_each(const struct chosen *chosen, const struct wish *w) {
    size_t failed = 0;
    for (size_t i = 0; i < chosen->heads.count; i++) {
        const struct f_head_row *row = &chosen->heads.rows[i]; char *session;
        if (!chosen->is[i]) continue;
        session = session_of(&row->head);
        if (w->all) printf("\nKilling hydra head '%s' (session: %s)...\n", row->branch, session ? session : ""); else printf("  Killing %s...\n", row->branch);
        free(session);
        if (!head_remove(row->branch, &w->how)) failed++;
        else if (w->all) printf("  Successfully killed hydra head '%s'\n", row->branch);
    }
    return failed;
}
static bool can_ask(void) { return isatty(STDIN_FILENO) && !unattended(); }
static int remove_all(const struct chosen *chosen, const struct wish *w) {
    size_t failed;
    if (!chosen->count) { puts("No active Hydra heads to kill"); return 0; }
    puts("The following hydra heads will be killed:");
    for (size_t i = 0; i < chosen->heads.count; i++) {
        char *session = chosen->is[i] ? session_of(&chosen->heads.rows[i].head) : NULL;
        if (session) printf("  %s -> %s\n", chosen->heads.rows[i].branch, session);
        free(session);
    }
    if (!w->force && !can_ask()) { fputs("Error: Cannot kill all sessions in non-interactive mode without --force\n", stderr); return 1; }
    putchar('\n');
    if (w->force) printf("Killing all %zu hydra heads (--force specified)...\n", chosen->count);
    else if (!confirmed("Kill all %zu hydra heads?", chosen->count)) { puts("Aborted"); return 0; }
    failed = remove_each(chosen, w);
    printf("\nKill all complete:\n  Succeeded: %zu\n", chosen->count - failed);
    if (failed) printf("  Failed: %zu\n", failed);
    return failed ? 1 : 0;
}
static int remove_group(const struct chosen *chosen, const struct wish *w) {
    size_t failed;
    if (!chosen->count) { printf("No sessions found in group '%s'\n", w->group); return 1; }
    if (!w->force && can_ask() && !confirmed("Kill all %zu sessions in group '%s'?", chosen->count, w->group)) { puts("Aborted"); return 0; }
    printf("Killing %zu sessions in group '%s'...\n", chosen->count, w->group);
    if ((failed = remove_each(chosen, w))) { fprintf(stderr, "Failed: %zu of %zu sessions were not killed\n", failed, chosen->count); return 1; }
    puts("Done");
    return 0;
}
/* One head can be named although it is stopped: a removal that failed half way
 * is finished that way. */
static int remove_one(const struct wish *w) {
    struct f_head head; char *session = f_head_of_branch(w->branch, &head) ? session_of(&head) : NULL; bool known = session && *session, ask = !w->force && can_ask();
    if (!known) printf("No session found for branch '%s'\n", w->branch);
    else if (!ask) printf("Removing head %s (session: %s) [non-interactive mode]\n", w->branch, session);
    free(session);
    if (!known) return 1;
    if (ask && !confirmed("Remove head %s? This closes its terminal and deletes its worktree; branch %s is kept.", w->branch, w->branch)) { puts("Aborted"); return 0; }
    if (head_remove(w->branch, &w->how)) { printf("Removed %s. Branch kept; 'hydra lifecycle %s' shows its history.\n", w->branch, w->branch); return 0; }
    fprintf(stderr, "Failed to remove head '%s'; see the messages above for what was left in place\n", w->branch);
    return 1;
}
int kill_command(int argc, char **argv) {
    struct wish wish = {.how = {TREE_ASK, "none"}}; struct chosen chosen; int status = 1;
    /* What is said stays in order with what git and hooks say. */
    (void)setvbuf(stdout, NULL, _IOLBF, 0);
    if (!read_words(&wish, argc, argv)) return 1;
    if (wish.branch && !wish.preview) return remove_one(&wish);
    if (choose(&chosen, &wish)) {
        if (wish.preview) { removal_preview(&chosen.heads, chosen.is); status = 0; }
        else status = wish.all ? remove_all(&chosen, &wish) : remove_group(&chosen, &wish);
    }
    free(chosen.is); f_heads_free(&chosen.heads);
    return status;
}
/* head-remove BRANCH [--protect-untracked]: after a landing. */
int head_remove_command(int argc, char **argv) {
    struct removal how = {argc == 2 && !strcmp(argv[1], "--protect-untracked") ? TREE_PROTECT : TREE_ASK, "none"};
    (void)setvbuf(stdout, NULL, _IOLBF, 0);
    return argc >= 1 && argc <= 2 && head_remove(argv[0], &how) ? 0 : 1;
}
