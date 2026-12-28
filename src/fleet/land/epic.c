#define _XOPEN_SOURCE 700
#include "fleet/land/land.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <string.h>

static bool landing_of(struct landing *landing, char *const words[4]) {
    landing->subject.by.command = "land";
    if (!subject_load(&landing->subject, words[0])) return false;
    return (!f_copy(landing->commit, COMMIT, words[1]) && !f_copy(landing->target, F_PATH, words[2]) && !f_copy(landing->into, sizeof(landing->into), words[3])) || f_say_failed(&landing->subject.by);
}
/* 1 when it merged, 0 when the target had it already, -1 when neither. record,
 * unless NULL, is where the landing is saved. */
static int land_held(struct landing *landing, const char *record) {
    int status = -1;
    if (!land_lock(&landing->subject)) return -1;
    if (land_possible(landing)) status = has_commit(landing->target, landing->commit) ? 0 : land_merge(landing) ? 1 : -1;
    if (status >= 0 && record) land_record(landing, record);
    land_unlock(&landing->subject);
    return status;
}
static int inner(char **argv) {
    struct landing landing = {.message = argv[4], .next = argv[5]};
    return landing_of(&landing, argv) && land_possible(&landing) && land_held(&landing, NULL) >= 0 ? 0 : 1;
}
static void say_landed(const struct landing *landing, const char *id, bool merged) {
    char now[COMMIT];
    if (!commit_of(landing->target, "HEAD", now)) *now = '\0';
    if (merged) printf("Landed the epic %s into %s: merge commit %.12s. Nothing was pushed.\n", id, landing->into, now);
    else printf("The epic %s is already merged: %s contains its commit %.12s. Nothing was changed there.\n", id, landing->into, landing->commit);
}
static int whole(char **argv) {
    char branch[300], message[300], next[F_PATH + 400]; const char *id = strrchr(argv[0], '/'), *open = argv[6]; struct landing landing = {.message = message, .next = next}; int status;
    id = id ? id + 1 : argv[0];
    if (f_format(branch, sizeof(branch), "%s-epic", id) || f_format(message, sizeof(message), "Land the epic %s", id) || f_format(next, sizeof(next), "merge %s into the epic in %s, commit there, and land again", argv[3], argv[4])) return 1;
    if (!landing_of(&landing, (char *const[]){branch, argv[1], argv[2], argv[3]}) || !land_possible(&landing)) return 1;
    /* As for one plan's result, no lock is held while the question is open. */
    if (!has_commit(landing.target, landing.commit) && !land_confirmed(&landing, "the results of the epic")) return 1;
    if ((status = land_held(&landing, *open ? NULL : argv[0])) < 0) return 1;
    say_landed(&landing, id, status > 0);
    if (*open) printf("It goes on with: %s\n", open); else head_retire(&landing.subject, !strcmp(argv[5], "1"));
    return 0;
}
int land_epic_command(int argc, char **argv) {
    struct subject subject = {.by = {.command = "land"}};
    (void)setvbuf(stdout, NULL, _IOLBF, 0);
    f_git_isolate_config();
    if (argc == 3 && !strcmp(argv[0], "part")) return land_result(argv[1], &(struct land_how){.epic = argv[2]});
    if (argc == 7 && !strcmp(argv[0], "inner")) return inner(argv + 1);
    if (argc == 8 && !strcmp(argv[0], "epic")) return whole(argv + 1);
    if (argc != 2 || strcmp(argv[0], "retire") || !subject_load(&subject, argv[1])) return 1;
    head_retire(&subject, false);
    return 0;
}
