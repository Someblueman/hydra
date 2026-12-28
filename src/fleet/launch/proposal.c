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

int plan_proposal_command(int argc, char **argv) {
    if (argc && !strcmp(argv[0], "propose")) return plan_propose(argc - 1, argv + 1);
    if (argc && !strcmp(argv[0], "proposal")) return plan_proposal(argc - 1, argv + 1);
    if (argc != 1 || strcmp(argv[0], "guided-policy")) return 2;
    fputs(PLAN_POLICY_GUIDED(""), stdout);
    return 0;
}
