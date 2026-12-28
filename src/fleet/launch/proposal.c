#define _XOPEN_SOURCE 700
#include "fleet/launch/launch.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* hydra workflow plan proposal: the user looks at a draft or sends it back. */

#define FEEDBACK_BYTES 4096U
#define ANSWER_BYTES (4U * 1024U * 1024U)

static bool say(const char *problem) { fprintf(stderr, "%s\n", problem); return false; }
static bool returned(const char *planning) {
    return plan_head_returned(planning) &&
        !say("This proposal was returned for changes. Wait for the agent to publish a revision with hydra workflow plan propose.");
}
/* The marker names the exact draft, so neither review nor launch can use it
 * until the agent publishes again. The feedback beside it is for the agent. */
static bool give_back(const char *planning, const char *branch, const char *feedback) {
    char draft[F_PATH], file[F_PATH], digest[65]; struct hydra_text text = {0}; char *whole; bool saved;
    if (!f_record_file(planning, "draft.json")) return say("No proposal to return: the agent has not published a draft for this head.");
    if (strlen(feedback) > FEEDBACK_BYTES) return say("Feedback is limited to 4096 bytes.");
    if (f_path(draft, sizeof(draft), planning, "draft.json") || f_path(file, sizeof(file), planning, "feedback") || f_hash(draft, digest)) return false;
    hydra_text_add(&text, feedback); hydra_text_add(&text, "\n");
    if (!(whole = hydra_text_take(&text))) return false;
    saved = !f_write(file, whole, strlen(whole), true) && f_record_put(planning, "returned", digest);
    free(whole);
    if (saved) printf("Proposal %.12s for %s returned for changes. It cannot be validated or executed until the agent publishes a revision with hydra workflow plan propose.\n", digest, branch);
    return saved;
}
static bool put_policy(const struct plan_head *head, const char *branch) {
    char profile[65];
    if (returned(head->planning) || !plan_head_policy(head->head.directory, head->planning, false)) return false;
    plan_head_profile(head->head.directory, profile);
    /* What follows is parsed exactly; notes go only to a terminal. */
    if (!*profile && isatty(STDERR_FILENO))
        fprintf(stderr, "Local policy for %s authorizes no agent profile: the head records none. Plans can run sh, git and make only.\n", branch);
    return true;
}
/* Prepares the policy, or sends the draft back when there is feedback. */
static bool change(const struct plan_head *head, const char *branch, const char *feedback) {
    char lock[96]; bool done;
    if (f_mkdirs(head->planning) || f_format(lock, sizeof(lock), "head_%s", head->head.id)) return false;
    if (!f_lock(lock, "publish planning proposal")) return say("Error: another command is changing this head; try again.");
    done = feedback ? give_back(head->planning, branch, feedback) : put_policy(head, branch);
    f_unlock(lock);
    return done;
}
int plan_proposal(int argc, char **argv) {
    struct plan_head head; bool policy = argc == 2 && !strcmp(argv[1], "--local-policy"), back = argc == 3 && !strcmp(argv[1], "--return") && *argv[2];
    if (argc != 1 && !policy && !back) return 2;
    if (!plan_head_load(&head, argv[0])) { (void)say("Select an existing head before proposing a plan."); return 1; }
    if (strpbrk(head.planning, "\t\n")) { (void)say("Planning paths cannot contain tabs or newlines."); return 1; }
    if ((policy || back) && !change(&head, argv[0], back ? argv[2] : NULL)) return 1;
    if (back) return 0;
    if (!f_record_file(head.planning, "draft.json")) {
        (void)say("No proposal from this agent yet. Ask it to discuss the objective, use hydra workflow plan schema, and publish with hydra workflow plan propose <draft.json>.");
        return 1;
    }
    if (returned(head.planning)) return 1;
    if (!f_record_file(head.planning, "policy.json")) { (void)say("Choose a local execution policy in Hydra before validating this proposal."); return 1; }
    printf("HYDRA_PLAN_PROPOSAL\t1\nP\t%s/draft.json\t%s/policy.json\n", head.planning, head.planning);
    return 0;
}

/* --- for commands that are still shell --- */

/* What a planning command printed: its answer is a line of JSON. */
static int diagnostics(char **argv) {
    char *text = malloc(ANSWER_BYTES + 1), *rest = NULL; size_t length;
    (void)argv;
    if (!text || f_read_fd(STDIN_FILENO, text, ANSWER_BYTES, &length)) { free(text); return 1; }
    for (char *line = strtok_r(text, "\n", &rest); line; line = strtok_r(NULL, "\n", &rest)) {
        json_object *answer = *line == '{' ? f_parse(line) : NULL;
        plan_diagnostics_print(answer, stdout);
        json_object_put(answer);
    }
    free(text);
    return 0;
}
static int guided_policy(char **argv) {
    (void)argv;
    fputs(PLAN_POLICY_GUIDED(""), stdout);
    return 0;
}
static int project_policy(char **argv) {
    char file[F_PATH];
    (void)argv;
    if (!plan_project_policy(file)) return 1;
    puts(file);
    return 0;
}
static int head_profile(char **argv) {
    char profile[65];
    plan_head_profile(argv[0], profile);
    if (*profile) puts(profile);
    return 0;
}
static int head_policy(char **argv) { return plan_head_policy(argv[0], argv[1], false) ? 0 : 1; }
static int head_returned(char **argv) { return plan_head_returned(argv[0]) ? 0 : 1; }
int plan_proposal_command(int argc, char **argv) {
    static const struct { const char *name; int words; int (*run)(char **argv); } others[] = {
        {"diagnostics", 0, diagnostics}, {"guided-policy", 0, guided_policy}, {"project-policy", 0, project_policy},
        {"head-profile", 1, head_profile}, {"head-policy", 2, head_policy}, {"returned", 1, head_returned}};
    if (argc && !strcmp(argv[0], "propose")) return plan_propose(argc - 1, argv + 1);
    if (argc && !strcmp(argv[0], "proposal")) return plan_proposal(argc - 1, argv + 1);
    for (size_t i = 0; argc && i < sizeof(others) / sizeof(others[0]); i++)
        if (argc == others[i].words + 1 && !strcmp(argv[0], others[i].name)) return others[i].run(argv + 1);
    return 2;
}
