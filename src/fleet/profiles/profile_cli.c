#define _XOPEN_SOURCE 700
#include "fleet/profiles/profiles.h"
#include "fleet/agent/agent.h"
#include "fleet/head/start.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/parallel.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* --- what a profile says of itself --- */

static const char *resume_of(const struct profile *is) {
    static const char *const names[] = {[RESUME_NONE] = "none", [RESUME_SESSION] = "session-id", [RESUME_LAST] = "cwd-last"};
    return names[is->resume];
}
static const char *confidence_of(const struct profile *is) {
    if (!is->agent) return "exact";
    return is->takes_task ? "verified-local-help" : "launch-only";
}
static const char *known_field(const struct profile *is, const char *field) {
    if (!strcmp(field, "executable")) return is->command;
    if (!strcmp(field, "tier")) return is->agent ? "1" : "0";
    if (!strcmp(field, "prompt_mode")) return is->takes_task ? "task-file" : "none";
    if (!strcmp(field, "resume_mode")) return resume_of(is);
    if (!strcmp(field, "confidence")) return confidence_of(is);
    return !strcmp(field, "adapter") ? "none" : "TERM,COLORTERM";
}
/* Those the user registered are in files of the same names. */
struct said { char text[F_PATH]; };
static struct said says(const struct profile *is, const char *field) {
    struct said said = {""}; char directory[F_PATH];
    if (!is->own) (void)f_copy(said.text, sizeof(said.text), known_field(is, field));
    else if (!f_format(directory, sizeof(directory), "%s/profiles/%s", f_home, is->name)) f_record_copy(directory, field, said.text, sizeof(said.text));
    return said;
}
/* Its program, or "" when that is not on this computer. */
static struct said program_of(const struct profile *is) {
    struct profile found = *is; struct said said = {""};
    if (profile_locate(&found)) (void)f_copy(said.text, sizeof(said.text), found.command);
    return said;
}

/* --- list and show --- */

static void list_one(const struct profile *is, void *context) {
    (void)context;
    printf("%-12s %-10s %-12s %s\n", is->name, *program_of(is).text ? "yes" : "no", says(is, "tier").text, says(is, "confidence").text);
}
static bool list(struct f_caller *by, int argc, char **argv) {
    if (argc) return f_say_no(by, "invalid_input", "run hydra agent list", "unexpected argument '%s'", argv[0]);
    puts("PROFILE      AVAILABLE  TIER         CONFIDENCE");
    profile_each(list_one, NULL);
    return true;
}
static bool show(struct f_caller *by, int argc, char **argv) {
    static const char *const fields[] = {"executable", "tier", "prompt_mode", "resume_mode", "environment", "adapter", "confidence", NULL};
    struct profile is; struct said program;
    if (argc != 1) return f_say_no(by, "invalid_input", "run hydra agent show <profile>", "name one profile");
    if (!profile_find(&is, argv[0])) return f_say_no(by, "unknown_profile", "run hydra agent list", "unknown profile '%s'", argv[0]);
    printf("Profile: %s\n", is.name);
    for (size_t i = 0; fields[i]; i++) printf("  %s: %s\n", fields[i], says(&is, fields[i]).text);
    program = program_of(&is);
    printf("  resolved_path: %s\n", *program.text ? program.text : "unavailable");
    return true;
}

/* --- doctor --- */

struct all { struct profile *rows; size_t count; };
static void count_one(const struct profile *is, void *context) { (void)is; ((struct all *)context)->count++; }
static void keep_one(const struct profile *is, void *context) { struct all *all = context; all->rows[all->count++] = *is; }
static json_object *ask_version(void *context, size_t item) {
    struct profile is = ((struct all *)context)->rows[item]; char version[201] = "";
    if (is.agent && profile_locate(&is)) profile_version(is.command, version);
    return json_object_new_string(version);
}
static void doctor_line(const struct profile *is, const char *version) {
    if (!is->agent) printf("[OK] %s: Tier 0 shell head\n", is->name);
    else if (!*program_of(is).text) printf("[INFO] %s: executable unavailable; deterministic fallback is Tier 0/none\n", is->name);
    else printf("[OK] %s: %s; prompt=%s; resume=%s; adapter=%s\n", is->name, version && *version ? version : "version unavailable",
        says(is, "prompt_mode").text, says(is, "resume_mode").text, says(is, "adapter").text);
}
static bool doctor(struct f_caller *by, int argc, char **argv) {
    struct all all = {0}; json_object *versions; size_t count;
    if (argc) return f_say_no(by, "invalid_input", "run hydra agent doctor", "unexpected argument '%s'", argv[0]);
    profile_each(count_one, &all);
    count = all.count; all.count = 0;
    if (!(all.rows = calloc(count, sizeof(*all.rows)))) return f_say_failed(by);
    profile_each(keep_one, &all);
    versions = f_parallel(all.count, F_PARALLEL, 4096, ask_version, &all);
    for (size_t i = 0; i < all.count; i++) doctor_line(&all.rows[i], f_text(json_object_array_get_idx(versions, i)));
    json_object_put(versions); free(all.rows);
    return true;
}

/* --- init: a profile of the user's own --- */

/* The executable is written last: without it there is no profile. */
static bool save(const char *name, const char *executable, const char *prompt) {
    const char *const values[][2] = {{"tier", "1"}, {"prompt_mode", prompt}, {"resume_mode", "none"}, {"adapter", "none"}, {"confidence", "user-declared"}, {"environment", "TERM,COLORTERM"}, {"executable", executable}};
    char directory[F_PATH]; bool good = !f_format(directory, sizeof(directory), "%s/profiles/%s", f_home, name) && !f_mkdirs(directory);
    for (size_t i = 0; good && i < sizeof(values) / sizeof(*values); i++) good = f_record_put(directory, values[i][0], values[i][1]);
    return good;
}
static bool name_free(const struct f_caller *by, const char *name) {
    char path[F_PATH];
    if (!agent_name(name)) return f_say_no(by, "invalid_input", "use lower-case letters, digits, - and _", "'%s' is not a profile name", name);
    if (profile_known(name)) return f_say_no(by, "invalid_input", "choose another name", "'%s' is an agent that Hydra knows", name);
    if (f_format(path, sizeof(path), "%s/profiles/%s/adapter.json", f_home, name) || f_present(path) != F_MISSING)
        return f_say_no(by, "invalid_input", "choose another name", "'%s' is a headless profile", name);
    return true;
}
static bool init(struct f_caller *by, int argc, char **argv) {
    static const char *const prompts[] = {"none", "task-file", NULL};
    const char *executable = "", *prompt = "none"; const struct f_option options[] = {{.name = "--executable", .text = &executable}, {.name = "--prompt-mode", .text = &prompt, .words = prompts}, {.name = NULL}};
    if (!argc || *argv[0] == '-') return f_say_no(by, "invalid_input", "run hydra agent init <name> --executable <absolute-path> [--prompt-mode none|task-file]", "a profile needs a name");
    if (!f_options(by, options, argc - 1, argv + 1) || !name_free(by, argv[0])) return false;
    if (*executable != '/' || !agent_program(executable)) return f_say_no(by, "invalid_input", "pass --executable with the absolute path of the agent's program", "'%s' is no program at an absolute path", executable);
    if (!save(argv[0], executable, prompt)) return f_say_failed(by);
    printf("Created agent profile '%s'\n", argv[0]);
    return true;
}

/* --- the commands --- */

int agent_command(int argc, char **argv) {
    static const struct { const char *name; bool (*run)(struct f_caller *by, int argc, char **argv); } actions[] = {
        {"list", list}, {"show", show}, {"default", agent_default}, {"doctor", doctor}, {"init", init}, {"locate", agent_locate}};
    static const char *const headless[] = {"contract", "probe", "import", NULL};
    struct f_caller by = {.command = "agent"}; const char *action; json_object *answer; int status;
    if (argc && f_listed(headless, argv[0])) {
        answer = agent_profile_cli(argc, argv); status = f_emit(answer);
        json_object_put(answer);
        return status;
    }
    f_caller_json(&by, &argc, argv);
    action = argc ? argv[0] : "list";
    for (size_t i = 0; i < sizeof(actions) / sizeof(*actions); i++)
        if (!strcmp(action, actions[i].name)) return actions[i].run(&by, argc ? argc - 1 : 0, argv + 1) ? 0 : 1;
    (void)f_say_no(&by, "invalid_input", "use list, show, default, doctor, init, locate, contract, probe or import", "unknown agent action '%s'", action);
    return 1;
}

static void describe(const struct profile *is, void *context) {
    static const char *const fields[] = {"prompt_mode", "resume_mode", "adapter", "confidence", NULL};
    bool *first = context;
    printf("%s{\"name\":\"%s\",\"available\":%s,\"tier\":%ld", *first ? "" : ",", is->name, *program_of(is).text ? "true" : "false", strtol(says(is, "tier").text, NULL, 10));
    for (size_t i = 0; fields[i]; i++) { printf(",\"%s\":", fields[i]); f_print_json(says(is, fields[i]).text); }
    putchar('}');
    *first = false;
}
int capabilities_command(int argc, char **argv) {
    bool first = true;
    if (argc != 1 || strcmp(argv[0], "--json")) return f_refuse(f_json_requested(argc, argv), "capabilities", "invalid_input", "--json is required and must be the only argument", "run hydra capabilities --json");
    fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"capabilities\",\"data\":{\"state_schema\":2,\"event_schema\":1,\"json_schema\":1,\"profiles\":[", stdout);
    profile_each(describe, &first);
    puts("]}}");
    return 0;
}
