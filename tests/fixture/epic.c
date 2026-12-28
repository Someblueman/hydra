/* Test-only: what the agents of an epic are told, and what Hydra does about
 * its failed parts, asked for directly.
 * Usage: fixture-epic divide BRANCH CHECKOUT GOAL
 *        fixture-epic plan PROJECT EPIC WORKTREE PART BRANCH PROFILE
 *        fixture-epic review PROJECT EPIC WORKTREE PART
 *        fixture-epic recover PROJECT EPIC WORKTREE RETRIES */
#include "fleet/plan/epic.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
const char *f_home, *f_hydra;

static int print(char *text) {
    if (!text) return 1;
    puts(text);
    free(text);
    return 0;
}
static void told(void *context, enum epic_recovery kind, const struct epic_part *part, long tried, long allowed, const char *why) {
    static const char *const names[] = {"retry", "conflict", "replan", "stalled"};
    (void)context;
    printf("%s\t%s\t%ld\t%ld\t%s\n", names[kind], part->id, tried, allowed, why);
}
int main(int argc, char **argv) {
    static struct epic epic; int at;
    if (argc == 5 && !strcmp(argv[1], "divide")) return print(epic_divider_prompt(argv[2], argv[3], argv[4]));
    if (argc < 6 || !epic_load(&epic, argv[2], argv[3], "approved.json", argv[4])) return 2;
    if (!strcmp(argv[1], "recover")) { epic_recover(&epic, strtol(argv[5], NULL, 10), told, NULL); return 0; }
    if ((at = plan_index(epic.parts, argv[5])) < 0) return 2;
    if (!strcmp(argv[1], "review")) return print(epic_reviewer_prompt(&epic, (size_t)at));
    return argc == 8 && !strcmp(argv[1], "plan") ? print(epic_planner_prompt(&epic, (size_t)at, argv[6], argv[7])) : 2;
}
