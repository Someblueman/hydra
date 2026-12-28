#define _XOPEN_SOURCE 700
#include "fleet/launch/launch.h"
#include "fleet/plan/plan.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>

void plan_head_profile(const char *directory, char profile[65]) {
    f_record_copy(directory, "profile", profile, 65);
    if (!plan_id(profile) || !strcmp(profile, "none")) *profile = '\0';
}
bool plan_project_policy(char file[F_PATH]) {
    char directory[F_PATH], project[64];
    return f_project_directory(directory, project) && !f_path(file, F_PATH, directory, "plan-policy.json") &&
        (f_record_file(directory, "plan-policy.json") || f_record_put(directory, "plan-policy.json", PLAN_POLICY_GUIDED("")));
}
/* The agent for steps: the project's own default, then the one for every
 * project, as profile_default in lib/profiles.sh has it. "" without either. */
static void default_for_steps(char profile[65]) {
    char *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"--git-common-dir", NULL}, *common = f_answer_line(argv), agents[F_PATH];
    *profile = '\0';
    if (common) f_record_copy(common, "hydra/default-step-profile", profile, 65);
    if (!*profile && !f_path(agents, sizeof(agents), f_home, "agents")) f_record_copy(agents, "default-step-profile", profile, 65);
    free(common);
}
bool plan_head_policy(const char *directory, const char *output, bool quiet) {
    char file[F_PATH], own[65], steps[65]; json_object *policy; bool written;
    if (!plan_project_policy(file)) return false;
    plan_head_profile(directory, own); default_for_steps(steps);
    if (!(policy = plan_policy_for(file, own, steps))) {
        if (!quiet) fputs("The project plan policy is unreadable; reset it with hydra plan policy --reset.\n", stderr);
        return false;
    }
    written = f_record_put(output, "policy.json", json_object_to_json_string_ext(policy, JSON_C_TO_STRING_PLAIN));
    json_object_put(policy);
    return written;
}
