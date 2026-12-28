#include "fleet/planning/planning.h"
#include "fleet/plan/plan.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <stdlib.h>
#include <string.h>

/* hydra plan policy: what plans in this project may do without asking. */

#define HELP "run hydra plan --help"

/* The settings, with what each needs; the limits can be given together. */
static const struct setting { const char *option, *needs; bool limit; } settings[] = {
    {"--allow-tool", "one tool name", false}, {"--remove-tool", "one tool name", false}, {"--steps", "one number", true}, {"--minutes", "one number", true}, {"--heads", "one number", true},
    {"--review", "one agent profile, or off", false}, {"--rounds", "one number", false}, {"--protect", "one path", false}, {"--unprotect", "one path", false},
    {"--push", "a branch, a pattern such as hydra/*, or off", false}};
static const struct setting *setting_of(const char *option) {
    for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); i++) if (!strcmp(option, settings[i].option)) return &settings[i];
    return NULL;
}
static bool refused(const struct f_caller *by, json_object *answer) {
    json_object *error = f_field(answer, "error");
    if (!answer) return false;
    (void)f_say_no(by, f_string(error, "code"), f_string(error, "recovery"), "%s", f_string(error, "message"));
    json_object_put(answer);
    return true;
}
static bool unknown(const struct f_caller *by, const char *word) {
    if (!strcmp(word, "--reset") || !strcmp(word, "--json")) return f_say_no(by, "invalid_arguments", HELP, "%s goes with nothing else", word);
    return f_say_no(by, "invalid_arguments", HELP, *word == '-' ? "unknown option '%s'" : "unexpected argument '%s'", word);
}
static bool words_fit(const struct f_caller *by, int argc, char **argv) {
    for (int i = 0; i < argc; i += 2) {
        const struct setting *setting = setting_of(argv[i]); bool alone = setting && !setting->limit;
        if (!setting) return unknown(by, argv[i]);
        if (i + 1 == argc || (alone && argc != 2)) return f_say_no(by, "invalid_arguments", HELP, "%s needs %s%s", argv[i], setting->needs, alone && argc > 1 ? " and nothing else" : "");
    }
    return true;
}
static bool save(const struct f_caller *by, const char *file, const char *text) {
    char directory[F_PATH], *name;
    if (f_copy(directory, sizeof(directory), file) || !(name = strrchr(directory, '/'))) return false;
    *name++ = '\0';
    return f_record_put(directory, name, text) || f_say_failed(by);
}
static bool change(const struct f_caller *by, const char *file, int argc, char **argv) {
    json_object *policy; bool good = true;
    if (!words_fit(by, argc, argv) || !f_by_user(by, "change the plan policy", "approve it from your own terminal with hydra plan approve, or in the control centre")) return false;
    policy = plan_read(file);
    for (int i = 0; good && i < argc; i += 2) good = !refused(by, plan_policy_edit(policy, argv[i] + 2, argv[i + 1]));
    good = good && save(by, file, json_object_to_json_string_ext(policy, JSON_C_TO_STRING_PLAIN));
    json_object_put(policy);
    return good;
}
static bool reset(const struct f_caller *by, const char *file) {
    return f_by_user(by, "change the plan policy", "approve it from your own terminal with hydra plan approve, or in the control centre") && save(by, file, PLAN_POLICY_GUIDED(""));
}

static int print_file(const char *file) {
    char *text = f_read(file, F_LIMIT);
    if (text) fputs(text, stdout);
    free(text);
    return text ? 0 : 1;
}
static int print_all(const struct f_caller *by, const char *file) {
    char agent[65];
    printf("Plan policy for this project (%s):\n", file);
    if (refused(by, plan_policy_text(file))) return 1;
    plan_steps_profile(agent);
    printf("  Steps that name no agent: %s (hydra agent default --steps)\nEvery plan is checked against it when it is proposed and when you approve it.\n"
        "Change it with hydra plan policy --allow-tool <tool> | --remove-tool <tool> | --steps <n> | --minutes <n> | --heads <n> | --review <profile>|off | --rounds <n> | --protect <path> | --unprotect <path> | --push <branch>|off | --reset.\n",
        *agent ? agent : "the agent that wrote the plan");
    return 0;
}
int plan_policy(const struct f_caller *by, int argc, char **argv) {
    char file[F_PATH]; bool alone = argc == 1, whole = alone && !strcmp(argv[0], "--reset");
    if (!plan_project_policy(file)) return f_say_no(by, "not_initialized", "run hydra init", "Hydra project identity is unavailable") ? 0 : 1;
    if (!argc) return print_all(by, file);
    if (alone && !strcmp(argv[0], "--json")) return print_file(file);
    if (!(whole ? reset(by, file) : change(by, file, argc, argv))) return 1;
    return refused(by, plan_policy_text(file)) ? 1 : 0;
}
