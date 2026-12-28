#define _XOPEN_SOURCE 700
#include "fleet/profiles/profiles.h"
#include "fleet/agent/agent.h"
#include "fleet/head/start.h"
#include "fleet/plan/plan.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define USAGE "run hydra agent default [<name>|off] [--steps] [--project]"

struct wish { const char *name; bool steps, project; };

char *default_everywhere(const char *key) {
    char agents[F_PATH];
    return f_path(agents, sizeof(agents), f_home, "agents") ? NULL : f_record_text(agents, key);
}
static bool keep_everywhere(const char *key, const char *name) {
    char agents[F_PATH], path[F_PATH];
    if (f_path(agents, sizeof(agents), f_home, "agents") || f_path(path, sizeof(path), agents, key)) return false;
    if (name) return !f_mkdirs(agents) && f_record_put(agents, key, name);
    return !unlink(path) || errno == ENOENT;
}

static bool runs_headless(const char *name) {
    json_object *contract = agent_profile(name); bool can = contract != NULL;
    json_object_put(contract);
    return can;
}
bool default_does_steps(const char *name) { return plan_id(name) && runs_headless(name); }
static bool can_do_steps(const struct f_caller *by, const char *name) {
    if (default_does_steps(name)) return true;
    if (runs_headless(name)) return f_say_no(by, "unsupported_profile", "import it under a name that starts with a letter and has single - or _ between letters and digits", "a plan cannot name '%s'", name);
    return f_say_no(by, "unsupported_profile", "use claude, codex, cursor, agy, opencode, pi or an imported profile", "'%s' cannot run a plan's steps: they are headless", name);
}
static bool change(const struct f_caller *by, const struct wish *wish, const char *key) {
    const char *name = strcmp(wish->name, "off") ? wish->name : NULL; struct profile profile;
    if (!f_by_user(by, "change the default agent", "change it from your own terminal")) return false;
    if (name && !(wish->steps ? can_do_steps(by, name) : profile_choose(&profile, name))) return false;
    return (wish->project ? f_project_set(key, name) : keep_everywhere(key, name)) || f_say_failed(by);
}

static void show(const char *label, const char *key, const char *without) {
    char *all = default_everywhere(key), *own = f_project_setting(key); bool everywhere = all && *all;
    if (own && *own) printf("%s: %s (this project; %s%s)\n", label, own, everywhere ? "all others: " : "no default for the others", everywhere ? all : "");
    else if (everywhere) printf("%s: %s (every project)\n", label, all);
    else printf("%s: %s\n", label, without);
    free(all); free(own);
}
static bool read_words(const struct f_caller *by, struct wish *wish, int argc, char **argv) {
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--steps")) wish->steps = true;
        else if (!strcmp(argv[i], "--project")) wish->project = true;
        else if (*argv[i] == '-') return f_say_no(by, "invalid_input", USAGE, "unknown option '%s'", argv[i]);
        else if (wish->name || !*argv[i]) return f_say_no(by, "invalid_input", USAGE, "name one agent");
        else wish->name = argv[i];
    }
    return true;
}
bool agent_default(struct f_caller *by, int argc, char **argv) {
    struct wish wish = {0}; char project[64];
    if (!read_words(by, &wish, argc, argv)) return false;
    if (wish.project && !f_project_id(project)) return f_say_no(by, "not_initialized", "run hydra init in the repository", "--project needs a registered project");
    if (wish.name && !change(by, &wish, wish.steps ? DEFAULT_STEPS : DEFAULT_HEADS)) return false;
    show("New heads", DEFAULT_HEADS, "no default; Hydra uses the only agent it finds");
    show("Plan steps", DEFAULT_STEPS, "the agent that wrote the plan");
    return true;
}
