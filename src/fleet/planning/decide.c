#include "fleet/planning/planning.h"
#include "fleet/approval/approval.h"
#include "fleet/plan/plan_status.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>

/* hydra plan decide: the user answers a question of a run. */

#define HELP "run hydra plan --help"

struct answer { const char *action, *step, *id; char run[F_PATH]; };
static bool no_question(const struct f_caller *by, const struct answer *answer) {
    char next[128];
    if (f_format(next, sizeof(next), "see hydra plan status %s", answer->id)) return false;
    return *answer->step ? f_say_no(by, "no_question", next, "run %s asks nothing at step %s", answer->id, answer->step) : f_say_no(by, "no_question", next, "run %s asks nothing", answer->id);
}

/* --- a plan on another computer --- */

/* The step that follows the plan passes the answer on. */
static bool answer_away(const struct f_caller *by, const struct answer *answer) {
    char away[F_PATH], step[256], host[256], next[128];
    if (f_path(away, sizeof(away), answer->run, "away")) return false;
    f_record_copy(away, "question-step", step, sizeof(step)); f_record_copy(away, "host", host, sizeof(host));
    if (*answer->step && strcmp(answer->step, step)) return no_question(by, answer);
    if (!f_record_is(answer->run, "state", "running")) return !f_format(next, sizeof(next), "see hydra plan status %s", answer->id) && f_say_no(by, "no_question", next, "run %s has ended here", answer->id);
    if (!f_record_put(away, "decision", answer->action)) return f_say_failed(by);
    printf("%s step %s; %s gets your answer now. Follow the run with: hydra plan status %s\n", !strcmp(answer->action, "approve") ? "Approved" : "Rejected", step, host, answer->id);
    return true;
}

/* --- a plan here --- */

/* The one step that asks, or the one that was named; its request. */
static bool asking(const struct f_caller *by, const struct answer *answer, char step[256], char request[F_PATH]) {
    char steps[F_PATH], found[F_PATH]; struct f_names names; struct hydra_text open = {0}; size_t count = 0; char *text; bool good = !f_path(steps, sizeof(steps), answer->run, "steps") && f_names_load(&names, steps, "");
    if (!good) return f_say_failed(by);
    for (size_t i = 0; good && i < names.count; i++) {
        if ((*answer->step && strcmp(answer->step, names.names[i])) || !plan_step_asks(answer->run, names.names[i], found)) continue;
        hydra_text_format(&open, "%s%s", count++ ? " " : "", names.names[i]);
        good = !f_copy(step, 256, names.names[i]) && !f_copy(request, F_PATH, found);
    }
    f_names_free(&names);
    text = hydra_text_take(&open);
    if (!count) good = no_question(by, answer);
    else if (count > 1) good = f_say_no(by, "ambiguous_question", "name one with --step", "several steps ask you something: %s", text ? text : "");
    free(text);
    return good;
}
static bool answer_here(const struct f_caller *by, const struct answer *answer) {
    char step[256], request[F_PATH], commit[80], next[200]; struct approval_run run; const char *id;
    if (!asking(by, answer, step, request) || !(id = strrchr(request, '/'))) return false;
    f_record_copy(request, "commit", commit, sizeof(commit));
    approval_open(&run, answer->run);
    if (!approval_answer(&run, id + 1, answer->action, "")) {
        (void)approval_wake(&run);
        return !f_format(next, sizeof(next), "the step asks again about the new commit: hydra plan status %s", answer->id) &&
            f_say_no(by, "question_changed", next, "the code changed since step %s asked, or it was answered meanwhile; your answer was not recorded", step);
    }
    printf("%s step %s on commit %.12s.", !strcmp(answer->action, "approve") ? "Approved" : "Rejected", step, commit);
    if (approval_wake(&run)) printf(" Follow the run with: hydra plan status %s\n", answer->id);
    else printf(" The run could not be continued; resume it with: hydra workflow resume %s\n", answer->id);
    return true;
}

static bool words(struct answer *answer, const struct f_caller *by, int argc, char **argv, const char **run) {
    for (int i = 0; i < argc; i++) {
        bool action = !strcmp(argv[i], "approve") || !strcmp(argv[i], "reject");
        if (action && *answer->action) return f_say_no(by, "invalid_arguments", HELP, "give one answer");
        if (action) answer->action = argv[i];
        else if (strcmp(argv[i], "--step")) { if (!plan_one_name(by, run, argv[i], "run")) return false; }
        else if (++i == argc || !*argv[i]) return f_say_no(by, "invalid_arguments", HELP, "--step needs a step");
        else answer->step = argv[i];
    }
    return *answer->action || f_say_no(by, "invalid_arguments", HELP, "decide needs approve or reject");
}
int plan_decide(const struct f_caller *by, int argc, char **argv) {
    struct answer answer = {.action = "", .step = ""}; const char *run = "";
    if (!words(&answer, by, argc, argv, &run) || !f_by_user(by, "answer a run's question", "answer it from your own terminal or in the control centre's Inbox") || !plan_run_find(answer.run, run)) return 1;
    answer.id = strrchr(answer.run, '/') + 1;
    return (plan_asks_away(answer.run) ? answer_away(by, &answer) : answer_here(by, &answer)) ? 0 : 1;
}
