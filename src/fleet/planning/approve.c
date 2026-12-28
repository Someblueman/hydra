#define _XOPEN_SOURCE 700
#include "fleet/planning/planning.h"
#include "fleet/plan/plan.h"
#include "fleet/state/records.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HELP "run hydra plan --help"

bool plan_one_name(const struct f_caller *by, const char **name, const char *word, const char *what) {
    if (*word == '-') return f_say_no(by, "invalid_arguments", HELP, "unknown option '%s'", word);
    if (**name) return f_say_no(by, "invalid_arguments", HELP, "name at most one %s", what);
    *name = word;
    return true;
}
static int summary(const struct draft *draft) {
    printf("Proposed by %s, revision %lld\n\n", draft->branch, (long long)draft->revision);
    return plan_operation((char *const[]){(char *)"summary", (char *)draft->compiled, NULL});
}

/* --- show --- */

static int show(const struct draft *draft, bool technical, bool json) {
    if (technical) return plan_operation((char *const[]){(char *)"preview", (char *)draft->compiled, NULL});
    if (json) return plan_operation((char *const[]){(char *)"summary", (char *)draft->compiled, (char *)"--json", NULL});
    if (summary(draft)) return 1;
    printf("\nApprove exactly this revision with: hydra plan approve %s\nRequest changes by telling the agent; the technical view is hydra plan show --technical.\n", draft->branch);
    return 0;
}
int plan_show(const struct f_caller *by, int argc, char **argv) {
    struct draft draft; const char *name = ""; bool technical = false, json = false; int status = 1;
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--technical")) { technical = true; json = false; }
        else if (!strcmp(argv[i], "--json")) { json = true; technical = false; }
        else if (!plan_one_name(by, &name, argv[i], "head")) return 1;
    }
    if (!draft_find(&draft, by, name)) return 1;
    if (draft_open(&draft, by)) status = show(&draft, technical, json);
    draft_close(&draft);
    return status;
}

/* --- approve --- */

static bool says_yes(void) {
    char *line = NULL; size_t size = 0; bool yes = getline(&line, &size, stdin) > 0;
    if (yes) line[strcspn(line, "\n")] = '\0';
    yes = yes && (!strcmp(line, "y") || !strcmp(line, "Y") || !strcmp(line, "yes") || !strcmp(line, "YES") || !strcmp(line, "Yes"));
    free(line);
    return yes;
}
/* By the digest that was reviewed before, or by an answer to what is shown. */
static bool agreed(const struct draft *draft, const struct f_caller *by, const char *accepted) {
    if (accepted) return !strcmp(accepted, draft->digest) ||
        f_say_no(by, "digest_mismatch", "review it again with hydra plan show --json and accept the digest it prints", "the plan is not the revision that digest names: it changed since it was reviewed");
    if (summary(draft)) return false;
    printf("\nRun revision %lld of this plan? [y/N] ", (long long)draft->revision);
    (void)fflush(stdout);
    if (says_yes()) return true;
    puts("Not approved; nothing ran.");
    return false;
}
static bool approve(const struct draft *draft, const struct f_caller *by, const char *accepted) {
    const struct launch_wish wish = {.digest = draft->digest, .compiled = draft->compiled, .root = draft->root, .head = draft->head.head.id, .instance = draft->head.instance}; char run[64];
    if (!agreed(draft, by, accepted)) return false;
    /* The approval stands only for the revision just shown. */
    if (!draft_current(draft)) return f_say_no(by, "proposal_changed", "review the new revision with hydra plan show", "the agent published a new revision while you were reviewing; nothing ran");
    if (!launch_begin(&wish, run)) return false;
    printf("Approved revision %lld of the plan from %s. Run %s started.\nFollow it with: hydra plan status %s\nWhen it finishes, review the result with: hydra plan review %s\n",
        (long long)draft->revision, draft->branch, run, run, run);
    return true;
}
static bool approve_words(const struct f_caller *by, int argc, char **argv, const char **name, const char **accepted) {
    for (int i = 0; i < argc; i++) {
        /* What an expert says, when an agent's environment is meant. */
        if (!strcmp(argv[i], "--allow-agent-environment")) { if (setenv("HYDRA_PLAN_ALLOW_AGENT", "1", 1)) return f_say_failed(by); }
        else if (strcmp(argv[i], "--accept")) { if (!plan_one_name(by, name, argv[i], "head")) return false; }
        else if (++i == argc || !*argv[i]) return f_say_no(by, "invalid_arguments", HELP, "--accept needs a digest");
        else *accepted = argv[i];
    }
    return true;
}
int plan_approve(const struct f_caller *by, int argc, char **argv) {
    struct draft draft; const char *name = "", *accepted = NULL; bool done;
    if (!approve_words(by, argc, argv, &name, &accepted) || !f_by_user(by, "approve a plan", "approve it from your own terminal with hydra plan approve, or in the control centre")) return 1;
    if (!accepted && !isatty(STDIN_FILENO))
        return f_say_no(by, "approval_required", "run hydra plan approve in your terminal; automation passes the digest hydra plan show --json printed", "approving a plan needs a terminal to answer on, or --accept <sha256>") ? 0 : 1;
    if (!draft_find(&draft, by, name)) return 1;
    done = draft_open(&draft, by) && approve(&draft, by, accepted);
    draft_close(&draft);
    return done ? 0 : 1;
}
