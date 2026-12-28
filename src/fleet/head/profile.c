#include "fleet/head/start.h"
#include "fleet/agent/agent.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* The agents Hydra knows. task is the option before the prompt; NULL when the
 * agent takes none on its command line. */
static const struct known { const char *name, *command, *task; enum profile_resume resume; } known[] = {
    {"none", "none", NULL, RESUME_NONE}, {"claude", "claude", "", RESUME_SESSION}, {"codex", "codex", "", RESUME_LAST},
    {"cursor", "cursor-agent", "-- ", RESUME_NONE}, {"agy", "agy", "--prompt-interactive=", RESUME_NONE}, {"opencode", "opencode", "--prompt=", RESUME_NONE},
    {"copilot", "copilot", NULL, RESUME_NONE}, {"aider", "aider", NULL, RESUME_NONE}, {"gemini", "gemini", NULL, RESUME_NONE}};
#define KNOWN (sizeof(known) / sizeof(*known))

/* --- finding one --- */

static const struct known *find_known(const char *name) {
    for (size_t i = 0; i < KNOWN; i++) if (!strcmp(known[i].name, name)) return &known[i];
    return NULL;
}
static bool directory_of(const char *name, char directory[F_PATH]) {
    return *name && strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_-") == strlen(name) && !f_format(directory, F_PATH, "%s/profiles/%s", f_home, name);
}
/* One the user registered keeps its meaning when Hydra learns an agent of the
 * same name. */
static bool load_own(struct profile *profile, const char *directory) {
    char resume[32];
    profile->own = profile->agent = true;
    f_record_copy(directory, "executable", profile->command, sizeof(profile->command));
    f_record_copy(directory, "resume_mode", resume, sizeof(resume));
    profile->takes_task = f_record_is(directory, "prompt_mode", "task-file");
    profile->resume = !strcmp(resume, "session-id") ? RESUME_SESSION : !strcmp(resume, "cwd-last") ? RESUME_LAST : RESUME_NONE;
    return *profile->command;
}
bool profile_find(struct profile *profile, const char *name) {
    char directory[F_PATH]; const struct known *is;
    *profile = (struct profile){0};
    if (!directory_of(name, directory) || f_copy(profile->name, sizeof(profile->name), name) || f_record_file(directory, "adapter.json")) return false;
    if (f_record_file(directory, "executable")) return load_own(profile, directory);
    if (!(is = find_known(name))) return false;
    profile->agent = is != known;
    profile->takes_task = is->task != NULL;
    profile->resume = is->resume;
    return !f_copy(profile->command, sizeof(profile->command), is->command);
}
bool profile_locate(struct profile *profile) {
    char *path = profile->agent ? agent_executable(profile->command, false) : NULL; bool found = !profile->agent || (path && !f_copy(profile->command, sizeof(profile->command), path));
    free(path);
    return found;
}

/* --- choosing one --- */

static bool choose_named(struct profile *profile, const char *wanted) {
    char directory[F_PATH];
    if (directory_of(wanted, directory) && f_record_file(directory, "adapter.json"))
        fprintf(stderr, "Error: '%s' is a headless profile; use hydra exec --profile %s --prompt-file <file>\n", wanted, wanted);
    else if (!profile_find(profile, wanted)) fprintf(stderr, "Error: unknown agent profile '%s'\n", wanted);
    else if (!profile_locate(profile)) fprintf(stderr, "Error: agent profile '%s' is not available on PATH\nNext: install it, choose another --profile, or use --no-agent\n", wanted);
    else return true;
    return false;
}
/* The project's own default, then the one for every project. */
static char *configured(void) {
    char *set = f_project_setting("default-profile"), agents[F_PATH];
    if (set && *set) return set;
    free(set);
    return f_path(agents, sizeof(agents), f_home, "agents") ? NULL : f_record_text(agents, "default-profile");
}
/* The only agent on this computer, or none; false when there are several. */
static bool find_only(struct profile *profile) {
    struct profile one; size_t count = 0;
    *profile = PROFILE_NONE;
    for (size_t i = 1; i < KNOWN; i++) if (profile_find(&one, known[i].name) && profile_locate(&one)) { *profile = one; count++; }
    return count < 2;
}
static bool choose_only(struct profile *profile) {
    if (find_only(profile)) return true;
    fputs("Error: multiple agent profiles are available; selection must be explicit\n"
        "Next: pass --profile <name>, set one with hydra agent default <name>, or use --no-agent\n", stderr);
    return false;
}
bool profile_choose(struct profile *profile, const char *wanted) {
    char *set; bool chosen;
    if (*wanted) return choose_named(profile, wanted);
    set = configured();
    chosen = set && *set ? choose_named(profile, set) : choose_only(profile);
    free(set);
    return chosen;
}
bool profile_usual(struct profile *profile) {
    char *set = configured(); bool found = set && *set ? profile_find(profile, set) && profile_locate(profile) : find_only(profile);
    free(set);
    return found;
}

/* --- all of them --- */

bool profile_known(const char *name) { return find_known(name) != NULL; }
void profile_each(void (*visit)(const struct profile *profile, void *context), void *context) {
    struct profile one; struct f_names own; char directory[F_PATH];
    for (size_t i = 0; i < KNOWN; i++) if (profile_find(&one, known[i].name)) visit(&one, context);
    if (f_path(directory, sizeof(directory), f_home, "profiles") || !f_names_load(&own, directory, "")) return;
    for (size_t i = 0; i < own.count; i++) if (!find_known(own.names[i]) && profile_find(&one, own.names[i])) visit(&one, context);
    f_names_free(&own);
}

/* --- its version --- */

void profile_version(const char *program, char version[201]) {
    char *argv[] = {(char *)program, (char *)"--version", NULL}; struct f_capture cap = {0}; size_t used = 0;
    if (!f_run(argv, NULL, 0, 5, &cap) && !cap.status && cap.out)
        for (const char *at = cap.out; *at && *at != '\n' && used < 200; at++) if (*at >= ' ' && *at <= '~') version[used++] = *at;
    version[used] = '\0';
    f_capture_free(&cap);
}
void profile_ask_version(struct profile *profile) {
    if (profile->agent && !profile->own && !*profile->version) profile_version(profile->command, profile->version);
}
/* The first "1.2.3" in it. */
static bool read_version(const char *text, int have[3]) {
    for (const char *at = text; *at; at++) {
        if (!isdigit((unsigned char)*at) || (at > text && isdigit((unsigned char)at[-1]))) continue;
        if (sscanf(at, "%9d.%9d.%9d", &have[0], &have[1], &have[2]) == 3) return true;
    }
    return false;
}
bool profile_at_least(const struct profile *profile, const int minimum[3]) {
    int have[3], at = 0;
    if (!read_version(profile->version, have)) return false;
    while (at < 2 && have[at] == minimum[at]) at++;
    return have[at] >= minimum[at];
}

/* --- its command line --- */

bool profile_conversation(char id[64]) {
    char seed[64], digest[65];
    if (!f_id_new("", "conversation", seed)) return false;
    f_sha256_text(seed, strlen(seed), digest);
    return !f_format(id, 64, "%.8s-%.4s-4%.3s-8%.3s-%.12s", digest, digest + 8, digest + 12, digest + 15, digest + 18);
}
static void add_quoted(struct hydra_text *line, const char *before, const char *value) {
    char *quoted = f_quote(value);
    if (quoted) { hydra_text_add(line, before); hydra_text_add(line, quoted); } else line->failed = true;
    free(quoted);
}
char *profile_launch(const struct profile *profile, const char *task, const char *conversation, const char *settings) {
    struct hydra_text line = {0}; const struct known *is = profile->own ? NULL : find_known(profile->name);
    if (task && !profile->takes_task) { fprintf(stderr, "Error: profile '%s' does not support safe task injection\n", profile->name); return NULL; }
    add_quoted(&line, "", profile->command);
    if (conversation && *conversation && !strcmp(profile->name, "claude")) add_quoted(&line, " --session-id ", conversation);
    if (settings) add_quoted(&line, " --settings ", settings);
    if (task) {
        hydra_text_add(&line, " "); hydra_text_add(&line, is ? is->task : "");
        add_quoted(&line, "\"$(cat ", task); hydra_text_add(&line, ")\"");
    }
    return hydra_text_take(&line);
}
char *profile_resume(const struct profile *profile, const char *conversation, const char *settings) {
    struct hydra_text line = {0}; bool named = profile->resume == RESUME_SESSION;
    if (profile->resume == RESUME_NONE || (named && !*conversation)) return NULL;
    add_quoted(&line, "", profile->command);
    if (named) add_quoted(&line, " --resume ", conversation); else hydra_text_add(&line, " resume --last");
    if (named && settings) add_quoted(&line, " --settings ", settings);
    return hydra_text_take(&line);
}
