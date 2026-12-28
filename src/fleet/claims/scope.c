#define _XOPEN_SOURCE 700
#include "fleet/claims/claims.h"
#include "fleet/state/locks.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include <fnmatch.h>
#include <stdlib.h>
#include <string.h>

/* The file scopes of a head has a line "read<TAB>pattern" or "write<TAB>pattern"
 * for each rule. */
#define SCOPES_LIMIT 1048576U
static char *rules_of(const struct subject *subject) {
    char path[F_PATH];
    return f_path(path, sizeof(path), subject->head.directory, "scopes") ? NULL : f_read(path, SCOPES_LIMIT);
}

/* --- set --- */

static bool add_rules(const struct f_caller *by, struct hydra_text *rules, int argc, char **argv) {
    for (int at = 0; at < argc; at += 2) {
        if (strcmp(argv[at], "--read") && strcmp(argv[at], "--write")) return f_say_no(by, "invalid_input", "use --read or --write", "unknown option '%s'", argv[at]);
        if (at + 1 == argc) return f_say_no(by, "invalid_input", "run hydra scope --help", "%s requires a pattern", argv[at]);
        if (!path_pattern(argv[at + 1])) return f_say_no(by, "invalid_input", "use a repository-relative shell pattern", "invalid relative scope pattern '%s'", argv[at + 1]);
        hydra_text_format(rules, "%s\t%s\n", argv[at] + 2, argv[at + 1]);
    }
    return argc || f_say_no(by, "invalid_input", "pass --write <pattern> or --read <pattern>", "at least one scope is required");
}
static bool save(const struct subject *subject, const char *rules) {
    char lock[96], path[F_PATH]; bool saved;
    if (f_format(lock, sizeof(lock), "head_%s", subject->head.id) || f_path(path, sizeof(path), subject->head.directory, "scopes") || !f_lock(lock, "parallel scope update")) return false;
    saved = !f_write(path, rules, strlen(rules), true);
    f_unlock(lock);
    return saved;
}
static int set(struct subject *subject, int argc, char **argv) {
    struct hydra_text text = {0}; char *rules = NULL; bool done = subject_load(subject, argv[1]) && add_rules(&subject->by, &text, argc - 2, argv + 2);
    if (done) done = ((rules = hydra_text_take(&text)) && save(subject, rules)) || f_say_failed(&subject->by);
    if (done) printf("Scope updated for %s\n", subject->branch);
    hydra_text_free(&text); free(rules);
    return done ? 0 : 1;
}

/* --- show and check --- */

static int show(struct subject *subject, int argc, char **argv) {
    char *rules;
    if (argc != 2) return f_refuse_argument(false, "scope", argv[2], "run hydra scope show <head>");
    if (!subject_load(subject, argv[1])) return 1;
    rules = rules_of(subject);
    if (rules && *rules) fputs(rules, stdout); else printf("No scope configured for %s\n", subject->branch);
    free(rules);
    return 0;
}
static const char *access_of(const char *path, const char *rules) {
    const char *access = "out-of-scope"; char pattern[F_PATH];
    for (const char *line = rules; *line; line += strcspn(line, "\n"), line += *line == '\n') {
        const char *tab = strchr(line, '\t'); size_t length = strcspn(line, "\n");
        if (!tab || tab >= line + length || f_format(pattern, sizeof(pattern), "%.*s", (int)(line + length - tab - 1), tab + 1) || !*pattern || fnmatch(pattern, path, 0)) continue;
        if (!strncmp(line, "write\t", 6)) return "writable";
        access = "read-only";
    }
    return access;
}
static int say_check(const struct subject *subject, const struct f_names *files, const char *rules) {
    size_t violations = 0;
    for (size_t i = 0; i < files->count; i++) violations += strcmp(access_of(files->names[i], rules), "writable") != 0;
    if (subject->by.json) { f_say_data(&subject->by, "check"); fputs("{\"branch\":", stdout); f_print_json(subject->branch); printf(",\"violations\":%zu,\"paths\":[", violations); }
    for (size_t i = 0; i < files->count; i++) {
        const char *access = access_of(files->names[i], rules);
        if (!subject->by.json) { printf("%s\t%s\n", access, files->names[i]); continue; }
        fputs(i ? ",{\"path\":" : "{\"path\":", stdout); f_print_json(files->names[i]); printf(",\"access\":\"%s\"}", access);
    }
    if (subject->by.json) puts("]}}");
    else { if (!files->count) puts("Scope check: no changed paths"); printf("Scope violations: %zu\n", violations); }
    return violations ? 1 : 0;
}
static int check(struct subject *subject, int argc, char **argv) {
    struct f_names files = {0}; char *rules; int status = 1;
    f_caller_json(&subject->by, &argc, argv);
    if (argc != 2) return f_refuse_argument(subject->by.json, "scope", argv[2], "run hydra scope check <head> --json");
    if (!subject_load(subject, argv[1])) return 1;
    rules = rules_of(subject);
    if (!rules || !*rules) (void)f_say_no(&subject->by, "unavailable", "run hydra scope set <head> --write '<pattern>'", "head has no configured scope");
    else if (!changed_files(&files, subject)) (void)f_say_no(&subject->by, "git_failed", "run git status in its worktree", "Git could not compare '%s' with its base", subject->branch);
    else status = say_check(subject, &files, rules);
    f_names_free(&files); free(rules);
    return status;
}
int scope_command(int argc, char **argv) {
    struct subject subject = {.by = {.command = "scope", .json = f_json_requested(argc, argv)}};
    if (!subject_words(&subject, argc, argv, "run hydra scope set|show|check <head>")) return 1;
    if (!strcmp(argv[0], "set")) return set(&subject, argc, argv);
    if (!strcmp(argv[0], "show")) return show(&subject, argc, argv);
    if (!strcmp(argv[0], "check")) return check(&subject, argc, argv);
    return f_say_no(&subject.by, "invalid_input", "use set, show, or check", "unknown action '%s'", argv[0]) ? 0 : 1;
}
