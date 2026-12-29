#define _XOPEN_SOURCE 700
#include "fleet/settings/settings.h"
#include "fleet/admission/admission.h"
#include "fleet/agent/agent.h"
#include "fleet/head/start.h"
#include "fleet/launch/launch.h"
#include "fleet/phone/phone.h"
#include "fleet/phone/serve.h"
#include "fleet/plan/plan.h"
#include "fleet/profiles/profiles.h"
#include "fleet/setup/setup.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* --- every computer's --- */

static void value(const char *name, const char *text) { printf("V\t%s\t%s\n", name, text ? text : ""); }
static void number(const char *name, int64_t of) { printf("V\t%s\t%" PRId64 "\n", name, of); }
static void take(const char *name, char *text) { value(name, text); free(text); }

static void print_own(void) {
    static const char *const names[] = {"theme", "motion", "pull-requests", NULL};
    char directory[F_PATH], text[64], name[32];
    for (size_t i = 0; names[i]; i++) {
        *text = '\0';
        if (!f_path(directory, sizeof(directory), f_home, "tui")) f_record_copy(directory, names[i], text, sizeof(text));
        if (!f_format(name, sizeof(name), "tui.%s", names[i])) value(name, text);
    }
}
static void print_phone(void) {
    char target[F_PATH];
    phone_target(target);
    value("phone.alerts", target);
    page_address(target);
    value("phone.page", target);
}
/* The run limits; without a policy, those that admission starts with. */
static void print_limits(void) {
    struct admission_policy policy;
    admission_policy_now(&policy);
    number("limit.host", policy.host_limit); number("limit.project", policy.project_limit); number("limit.disk", policy.disk_floor_kb);
    number("limit.queue", policy.queue_limit); value("limit.labels", policy.labels);
}

/* The agents a new task can start with, then those that can do a plan's steps:
 * only the ones found on this computer. */
static void print_agent(const struct profile *profile, void *context) {
    struct profile found = *profile;
    (void)context;
    if (profile_locate(&found)) printf("A\theads\t%s\n", profile->name);
}
static void print_step_agent(const char *name) {
    json_object *profile = agent_profile(name); char *program = profile ? agent_executable(f_string(profile, "executable"), false) : NULL;
    if (program) printf("A\tsteps\t%s\n", name);
    free(program); json_object_put(profile);
}
static void print_agents(void) {
    struct f_names own; char directory[F_PATH], file[F_PATH];
    profile_each(print_agent, NULL);
    for (size_t i = 0; setup_agent_profile(i); i++) print_step_agent(setup_agent_profile(i));
    if (f_path(directory, sizeof(directory), f_home, "profiles") || !f_names_load(&own, directory, "")) return;
    for (size_t i = 0; i < own.count; i++)
        if (!f_format(file, sizeof(file), "%s/adapter.json", own.names[i]) && f_record_file(directory, file) && default_does_steps(own.names[i])) printf("A\tsteps\t%s\n", own.names[i]);
    f_names_free(&own);
}

/* --- the project's, when Hydra was started in a checkout --- */

static void print_notices(void) {
    char *common = f_answer_path((char *[]){(char *)"git", (char *)"rev-parse", (char *)"--git-common-dir", NULL}), path[F_PATH], *rules, *rest = NULL;
    rules = common && !f_path(path, sizeof(path), common, "hydra/notifications") ? f_read(path, F_LIMIT) : NULL;
    for (char *line = rules ? strtok_r(rules, "\n", &rest) : NULL; line; line = strtok_r(NULL, "\n", &rest)) {
        char *event = line, *how = strchr(line, ' ');
        if (!how) continue;
        *how++ = '\0';
        if (!strcmp(event, "lifecycle.waiting")) value("notify.waiting", how);
        else if (!strcmp(event, "lifecycle.turn-ended")) value("notify.turn", how);
    }
    free(common); free(rules);
}
/* The plan policy, or the one the project would start with. Reading does not
 * write it, as hydra plan policy does. */
static void print_policy(void) {
    char directory[F_PATH], project[64], file[F_PATH]; json_object *policy = NULL; enum f_presence there = F_MISSING;
    if (f_project_directory(directory, project) && !f_path(file, sizeof(file), directory, "plan-policy.json")) there = f_load_json(file, F_LIMIT, &policy);
    if (there == F_MISSING) policy = f_parse(PLAN_POLICY_GUIDED(""));
    plan_policy_rows(policy);
    json_object_put(policy);
}
static void print_project(void) {
    char *root = f_answer_path((char *[]){(char *)"git", (char *)"rev-parse", (char *)"--show-toplevel", NULL}), *name = root ? strrchr(root, '/') : NULL, project[64];
    if (name) {
        for (char *at = ++name; *at; at++) if (*at == '\t' || *at == '\n') *at = ' ';
        printf("P\t%s\t%s\n", f_project_id(project) ? "registered" : "new", name);
        take("project.heads", f_project_setting(DEFAULT_HEADS)); take("project.steps", f_project_setting(DEFAULT_STEPS));
        print_notices(); print_policy();
    }
    free(root);
}
int settings_rows_command(int argc, char **argv) {
    (void)argv;
    if (argc) return 2;
    puts("HYDRA_SETTINGS\t1");
    take("agent.heads", default_everywhere(DEFAULT_HEADS)); take("agent.steps", default_everywhere(DEFAULT_STEPS));
    print_own(); print_phone(); print_limits(); print_agents(); print_project();
    puts("END");
    return 0;
}

/* --- the control centre's own --- */

static bool seconds(const char *text) { return *text && strlen(text) < 6 && strspn(text, "0123456789") == strlen(text) && strtol(text, NULL, 10) <= 86400; }
static const struct { const char *name, *values[4], *takes; } own[] = {
    {"theme", {"terminal", "dark", "light"}, "theme is terminal, dark, light or default"},
    {"motion", {"on", "off"}, "motion is on, off or default"},
    {"pull-requests", {NULL}, "pull-requests is a number of seconds up to 86400, 0 for never, or default"}};
static bool put(const char *name, const char *text) {
    char directory[F_PATH], path[F_PATH];
    if (f_path(directory, sizeof(directory), f_home, "tui") || f_path(path, sizeof(path), directory, name)) return false;
    if (strcmp(text, "default")) return !f_mkdirs(directory) && f_record_put(directory, name, text);
    return !unlink(path) || errno == ENOENT;
}
int settings_set_command(int argc, char **argv) {
    size_t at = 0; const size_t count = sizeof(own) / sizeof(*own);
    if (argc != 2) { fputs("Usage: hydra tui --set theme|motion|pull-requests VALUE|default\n", stderr); return 2; }
    while (at < count && strcmp(own[at].name, argv[0])) at++;
    if (at == count) { fprintf(stderr, "Error: unknown setting '%s'; hydra tui --set takes theme, motion or pull-requests\n", argv[0]); return 2; }
    if (strcmp(argv[1], "default") && !(own[at].values[0] ? f_listed(own[at].values, argv[1]) : seconds(argv[1]))) { fprintf(stderr, "Error: %s\n", own[at].takes); return 2; }
    if (put(argv[0], argv[1])) return 0;
    fprintf(stderr, "Error: the setting could not be saved in %s/tui\nNext: check its free space and permissions\n", f_home);
    return 1;
}
