#define _XOPEN_SOURCE 700
#include "fleet/head/start.h"
#include <stdlib.h>
#include <string.h>

/* hydra regenerate: a new instance for every head whose terminal is gone, as
 * after a restart of the computer. */
enum outcome { CREATED, SKIPPED, FAILED, OUTCOMES };
static enum outcome regenerate(const struct f_head_row *row) {
    char *argv[] = {row->branch, NULL}, *mode = f_head_field(&row->head, "terminal-mode"), *session = f_head_field(&row->head, "session");
    bool headless = (mode && !strcmp(mode, "headless")) || (session && !strcmp(session, "-")), live = session && f_session_there(session, row->head.project);
    free(mode); free(session);
    if (headless) printf("Headless head '%s' has no terminal to regenerate; keeping its durable instance\n", row->branch);
    else if (live) printf("Session already exists for '%s'; skipping\n", row->branch);
    else return resume_command(1, argv) ? FAILED : CREATED;
    return SKIPPED;
}
int regenerate_command(int argc, char **argv) {
    struct f_heads heads; size_t listed = 0; int count[OUTCOMES] = {0}; bool loaded;
    (void)argv;
    (void)setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc) { fputs("Usage: hydra regenerate\n", stderr); return 1; }
    puts("Regenerating dead heads as new lifecycle instances...");
    loaded = f_heads_load(&heads);
    for (size_t i = 0; i < heads.count; i++) if (f_head_listed(&heads.rows[i])) { listed++; count[regenerate(&heads.rows[i])]++; }
    f_heads_free(&heads);
    if (!loaded || !listed) { puts("No Hydra heads to regenerate"); return 0; }
    printf("\nRegeneration complete:\n  Created: %d\n  Skipped: %d\n  Failed: %d\n", count[CREATED], count[SKIPPED], count[FAILED]);
    return count[FAILED] ? 1 : 0;
}
