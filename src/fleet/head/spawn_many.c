#define _XOPEN_SOURCE 700
#include "fleet/head/spawn.h"
#include "fleet/head/head.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Several heads at once, called <branch>-1, <branch>-2 and so on. */
struct batch { const struct spawn_wish *wish; long total, number; size_t failed; struct words made; char first[256]; };

static bool begin(struct batch *b) {
    if (b->total <= 3 || confirmed("Are you sure you want to spawn %ld sessions?", b->total)) return true;
    fputs("Aborted\n", stderr);
    return false;
}
static void take_back(const struct batch *b) {
    puts("Rolling back created heads...");
    for (size_t i = 0; i < b->made.count; i++) {
        char *argv[] = {(char *)f_hydra, (char *)"kill", (char *)"--force", b->made.at[i], NULL}; struct f_capture cap = {0};
        printf("Removing %s...\n", b->made.at[i]);
        (void)f_run(argv, NULL, 0, 600, &cap);
        f_capture_free(&cap);
    }
}
/* False once the user gave up and those made so far are gone. */
static bool make_one(struct batch *b, const struct profile *profile, const char *with) {
    struct spawn_wish wish = *b->wish; struct start start; char branch[300]; bool made; long number = ++b->number;
    wish.branch = branch; wish.profile = *profile;
    if (f_format(branch, sizeof(branch), "%s-%ld", b->wish->branch, number)) return false;
    printf("\n[%ld/%ld] Creating head '%s'%s%s...\n", number, b->total, branch, *with ? " with " : "", with);
    if ((made = spawn_head(&wish, &start))) {
        if (!b->made.count && f_copy(b->first, sizeof(b->first), start.session)) *b->first = '\0';
        words_add(&b->made, branch, strlen(branch));
        printf("[%ld/%ld] Successfully created session: %s\n", number, b->total, start.session);
        return true;
    }
    b->failed++;
    fprintf(stderr, "[%ld/%ld] Failed to create head '%s'\n", number, b->total, branch);
    if (number >= b->total || confirmed("Continue with remaining heads?")) return true;
    take_back(b);
    return false;
}
static int finish(const struct batch *b) {
    printf("\nBulk spawn complete:\n  Succeeded: %zu\n  Failed: %zu\n", b->made.count, b->failed);
    if (*b->first && isatty(STDIN_FILENO) && isatty(STDOUT_FILENO)) {
        printf("\nSwitching to first session '%s'...\n", b->first);
        (void)!terminal_show(b->first);
    }
    return b->failed ? 1 : 0;
}

/* --- "claude:2,codex:1" --- */

struct part { struct profile profile; char name[65]; long count; };
struct parts { struct part *all; size_t count; };
static bool wrong(const char *what, const char *value) { fprintf(stderr, "Error: %s%s\n", what, value); return false; }
static bool find_agent(struct part *part) {
    static const char *const agents[] = {"claude", "codex", "cursor", "agy", "opencode", "copilot", "aider", "gemini", NULL}; const char *skip = getenv("HYDRA_SKIP_AI");
    if (!f_listed(agents, part->name)) {
        fprintf(stderr, "Error: Unsupported AI command: %s\nSupported: claude, codex, cursor, agy, opencode, copilot, aider, gemini\n"
            "Next: pass --no-agent for a shell-only head, or pass --ai with a supported tool\n", part->name);
        return false;
    }
    part->profile = PROFILE_NONE;
    if (skip && *skip) return true;
    if (!profile_find(&part->profile, part->name) || !profile_locate(&part->profile)) {
        fprintf(stderr, "Error: AI command '%s' is not installed or not on PATH\nNext: pass --no-agent to spawn a shell-only head, install '%s', or choose another with --profile\n", part->name, part->name);
        return false;
    }
    profile_ask_version(&part->profile);
    return true;
}
static bool read_part(struct part *part, const char *text, size_t length) {
    char pair[96], *colon, *count;
    if (f_format(pair, sizeof(pair), "%.*s", (int)length, text) || !(colon = strchr(pair, ':')) || colon == pair || !colon[1]) return wrong("Invalid agent specification: ", pair);
    *colon = '\0'; count = colon + 1;
    if (strspn(count, "0123456789") != strlen(count) || strlen(count) > 4 || (part->count = atol(count)) < 1) { fprintf(stderr, "Error: Invalid count for %s: %s\n", pair, count); return false; }
    return !f_copy(part->name, sizeof(part->name), pair) && find_agent(part);
}
static bool read_parts(struct parts *parts, const char *agents, long *total) {
    for (size_t length; *agents; agents += agents[length] ? length + 1 : length) {
        struct part *grown = realloc(parts->all, (parts->count + 1) * sizeof(*grown));
        if (!grown) return false;
        parts->all = grown; grown[parts->count] = (struct part){.count = 0};
        length = strcspn(agents, ",");
        if (!read_part(&grown[parts->count], agents, length)) return false;
        *total += grown[parts->count++].count;
    }
    return parts->count || wrong("Invalid agent specification: ", "");
}
static bool make_part(struct batch *b, const struct part *part) {
    printf("\nCreating %ld session(s) with %s...\n", part->count, part->name);
    for (long i = 0; i < part->count; i++) if (!make_one(b, &part->profile, part->name)) return false;
    return true;
}
static bool make_mixed(struct batch *b, const char *agents) {
    struct parts parts = {0}; bool going;
    printf("Parsing agents specification: %s\n", agents);
    going = read_parts(&parts, agents, &b->total) && begin(b);
    if (going) printf("Spawning %ld sessions with mixed agents...\n", b->total);
    for (size_t i = 0; going && i < parts.count; i++) going = make_part(b, &parts.all[i]);
    free(parts.all);
    return going;
}
static bool make_same(struct batch *b) {
    bool going = begin(b);
    if (going) printf("Spawning %ld sessions based on '%s'...\n", b->total, b->wish->branch);
    while (going && b->number < b->total) going = make_one(b, &b->wish->profile, "");
    return going;
}
int spawn_many(const struct spawn_wish *wish, long count, const char *agents) {
    struct batch b = {.wish = wish, .total = *agents ? 0 : count}; int status = (*agents ? make_mixed(&b, agents) : make_same(&b)) ? finish(&b) : 1;
    words_free(&b.made);
    return status;
}
