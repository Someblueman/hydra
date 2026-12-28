#define _XOPEN_SOURCE 700
#include "fleet/head/spawn.h"
#include "fleet/head/head.h"
#include "fleet/head/helper.h"
#include "fleet/state/lifecycle.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TASK_LIMIT 65536U

/* --- the words --- */

enum value { BRANCH, LAYOUT, COUNT, PROFILE, PROMPT, PROMPT_FILE, POLICY, READS, WRITES, AGENTS, ISSUE, GROUP, AFTER, PULL, TEMPLATE, VALUES };
enum flag { ATTACH, RESUME, NO_AGENT, HEADLESS, DRY_RUN, ISSUE_BODY, PULL_NEW, FLAGS };
/* What the user typed; "" for what was not. scopes has a line for each rule,
 * "read" or "write", a tab and the pattern. */
struct typed { const char *values[VALUES]; bool given[VALUES], flags[FLAGS]; struct hydra_text scopes; };

static bool refuse(const char *what) { fprintf(stderr, "Error: %s\n", what); return false; }
static bool take_flag(struct typed *t, const char *word) {
    static const char *const names[FLAGS] = {"--attach", "--resume", "--no-agent", "--headless", "--dry-run", "--issue-body", "--pr-new"};
    for (size_t i = 0; i < FLAGS; i++) if (!strcmp(word, names[i])) return t->flags[i] = true;
    return false;
}
/* An absolute pattern, or one that leaves the repository, names nothing in it. */
static bool pattern_valid(const char *pattern) {
    size_t length = strlen(pattern);
    return length && *pattern != '/' && !strpbrk(pattern, "\t\n") && strncmp(pattern, "../", 3) && !strstr(pattern, "/../") && !(length > 2 && !strcmp(pattern + length - 3, "/.."));
}
static bool take_value(struct typed *t, enum value which, const char *value) {
    if (which == READS || which == WRITES) {
        if (!pattern_valid(value)) { fprintf(stderr, "Error: invalid scope pattern '%s'\n", value); return false; }
        hydra_text_format(&t->scopes, "%s%s\t%s", t->scopes.length ? "\n" : "", which == READS ? "read" : "write", value);
    }
    t->values[which] = value;
    return t->given[which] = true;
}
/* *used is how many words it took; none when it is no option. */
static bool take_option(struct typed *t, char **words, int left, int *used) {
    static const struct { const char *name; enum value which; const char *what; } options[] = {
        {"-l", LAYOUT, "a layout"}, {"--layout", LAYOUT, "a layout"}, {"-n", COUNT, "a number"}, {"--count", COUNT, "a number"},
        {"--ai", PROFILE, "a profile name"}, {"--profile", PROFILE, "a profile name"}, {"--prompt", PROMPT, "task text"}, {"--prompt-file", PROMPT_FILE, "a path"},
        {"--completion-policy", POLICY, "declared-done, observed-exit-zero, or either"}, {"--scope-read", READS, "a repository-relative pattern"},
        {"--scope-write", WRITES, "a repository-relative pattern"}, {"--agents", AGENTS, "agents, such as claude:2,codex:1"}, {"-i", ISSUE, "a number"}, {"--issue", ISSUE, "a number"},
        {"-g", GROUP, "a group name"}, {"--group", GROUP, "a group name"}, {"--after", AFTER, "a branch"}, {"--pr", PULL, "a number"},
        {"-t", TEMPLATE, "a template name"}, {"--template", TEMPLATE, "a template name"}};
    size_t at = 0;
    *used = 0;
    while (at < sizeof(options) / sizeof(*options) && strcmp(words[0], options[at].name)) at++;
    if (at == sizeof(options) / sizeof(*options)) return true;
    if (left < 2) { fprintf(stderr, "Error: %s requires %s\n", words[0], options[at].what); return false; }
    *used = 2;
    return take_value(t, options[at].which, words[1]);
}
static bool read_words(struct typed *t, int argc, char **argv) {
    for (int i = 0, used; i < argc; i += used) {
        if (take_flag(t, argv[i])) { used = 1; continue; }
        if (!take_option(t, argv + i, argc - i, &used)) return false;
        if (used) continue;
        if (*argv[i] == '-') return usage_refused("spawn", "Unknown option '%s'", argv[i]);
        if (t->given[BRANCH]) return usage_refused("spawn", "Too many arguments");
        used = 1;
        if (*argv[i]) t->given[BRANCH] = true;
        t->values[BRANCH] = argv[i];
    }
    return true;
}

/* --- which of them go together --- */

static long count_of(const struct typed *t) {
    const char *count = t->values[COUNT];
    if (!t->given[COUNT]) return 1;
    return *count && strlen(count) < 4 && strspn(count, "0123456789") == strlen(count) ? atol(count) : 0;
}
static bool many(const struct typed *t) { return count_of(t) > 1 || *t->values[AGENTS]; }
struct rule { bool broken; const char *what; };
static bool follow(const struct rule *rules, size_t count) {
    for (size_t i = 0; i < count; i++) if (rules[i].broken) return refuse(rules[i].what);
    return true;
}
static bool sources_agree(const struct typed *t) {
    const bool *is = t->given, *flag = t->flags; int tasks = is[PROMPT] + is[PROMPT_FILE] + flag[ISSUE_BODY];
    const struct rule rules[] = {
        {count_of(t) < 1 || count_of(t) > 10, "Count must be a number between 1 and 10"},
        {is[ISSUE] && is[BRANCH], "Cannot specify both branch name and issue number"}, {is[ISSUE] && many(t), "Cannot use bulk spawn options with --issue"},
        {is[ISSUE] && is[PULL], "Cannot specify both --issue and --pr"}, {is[PULL] && is[BRANCH], "Cannot specify both branch name and --pr"},
        {is[PULL] && many(t), "Cannot use bulk spawn options with --pr"}, {tasks > 1, "choose only one task source"},
        {flag[ISSUE_BODY] && !is[ISSUE], "--issue-body requires --issue <number>"}};
    return follow(rules, sizeof(rules) / sizeof(*rules));
}
static bool has_task(const struct typed *t) { return t->given[PROMPT] || t->given[PROMPT_FILE] || t->flags[ISSUE_BODY]; }
static bool has_scope(const struct typed *t) { return t->given[READS] || t->given[WRITES]; }
/* What several heads at once do not have. */
static bool several_agree(const struct typed *t) {
    const bool *is = t->given, *flag = t->flags;
    const struct rule rules[] = {
        {flag[HEADLESS], "--headless currently requires a single head"}, {flag[ATTACH] || flag[RESUME], "--attach and --resume require a single head"},
        {has_task(t) || flag[DRY_RUN], "task injection and dry-run currently require a single head"}, {has_scope(t), "scoped spawn currently requires a single head"},
        {is[TEMPLATE] || flag[PULL_NEW] || is[POLICY], "--template, --pr-new and --completion-policy require a single head"}, {is[AFTER], "Cannot use --after with bulk spawn options"}};
    return !many(t) || follow(rules, sizeof(rules) / sizeof(*rules));
}
static bool options_agree(const struct typed *t) {
    const bool *is = t->given, *flag = t->flags; const char *const *value = t->values; bool described = has_task(t) || has_scope(t) || is[TEMPLATE];
    const struct rule rules[] = {
        {flag[NO_AGENT] && (*value[PROFILE] || *value[AGENTS]), "--no-agent cannot be combined with --profile/--ai"},
        {flag[HEADLESS] && *value[PROFILE] && strcmp(value[PROFILE], "none"), "--headless cannot launch an interactive profile; use hydra exec --profile with a headless adapter"},
        {flag[ATTACH] && flag[HEADLESS], "--attach cannot be combined with --headless (a headless head has no terminal)"},
        {flag[RESUME] && (described || flag[PULL_NEW] || is[AFTER]),
            "--resume reuses the head's recorded task and metadata; it cannot be combined with --prompt, --prompt-file, --issue-body, --scope-*, --template, --pr-new, or --after"},
        {*value[AGENTS] && *value[PROFILE], "Cannot use both --ai and --agents options"}, {is[AFTER] && !*value[AFTER], "Empty dependency specification"}};
    return follow(rules, sizeof(rules) / sizeof(*rules)) && several_agree(t);
}
static bool words_valid(const struct typed *t) {
    static const char *const layouts[] = {"default", "dev", "full", NULL}, *const policies[] = {"declared-done", "observed-exit-zero", "either", NULL}; const char *group = t->values[GROUP];
    if (*group && group[strspn(group, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")]) {
        fprintf(stderr, "Error: Invalid group name '%s' (use alphanumeric, dash, underscore)\n", group);
        return false;
    }
    if (t->given[POLICY] && !f_listed(policies, t->values[POLICY])) { fprintf(stderr, "Error: invalid completion policy '%s'\n", t->values[POLICY]); return false; }
    if (!t->given[LAYOUT] || f_listed(layouts, t->values[LAYOUT])) return true;
    fprintf(stderr, "Error: Invalid layout '%s' (allowed: default, dev, full)\n", t->values[LAYOUT]);
    return false;
}

/* --- from the words to a wish --- */

/* What the wish borrows from, besides the words. */
struct kept { char *branch, *task, *scopes, *layout, *agent; };
static void kept_free(struct kept *kept) { free(kept->branch); free(kept->task); free(kept->scopes); free(kept->layout); free(kept->agent); }

static bool find_branch(const struct typed *t, struct kept *kept, struct spawn_wish *wish) {
    if (*t->values[ISSUE]) kept->branch = github_issue_branch(t->values[ISSUE]);
    else if (*t->values[PULL]) kept->branch = github_pull_branch(t->values[PULL], t->flags[DRY_RUN]);
    else if (!*t->values[BRANCH]) return usage_refused("spawn", "Branch name is required");
    if (*t->values[ISSUE] || *t->values[PULL]) wish->branch = kept->branch;
    return wish->branch && branch_valid(wish->branch);
}
/* What the command line left open comes from the template. */
static bool read_template(const struct typed *t, struct kept *kept, struct spawn_wish *wish, const char **agent) {
    static const char *const layouts[] = {"default", "dev", "full", NULL}; char path[F_PATH];
    if (!*wish->template) return true;
    if (!template_find(wish->template, path)) return false;
    kept->layout = t->given[LAYOUT] ? NULL : template_field(path, "layout");
    kept->agent = *t->values[PROFILE] ? NULL : template_field(path, "ai_tool");
    if (kept->agent) *agent = kept->agent;
    if (!kept->layout || !*kept->layout) return true;
    wish->layout = kept->layout;
    if (f_listed(layouts, kept->layout)) return true;
    fprintf(stderr, "Error: Invalid layout '%s' (allowed: default, dev, full)\n", kept->layout);
    return false;
}
static bool find_agent(const struct typed *t, struct spawn_wish *wish, const char *agent) {
    const char *skip = getenv("HYDRA_SKIP_AI");
    wish->profile = PROFILE_NONE;
    if (*t->values[AGENTS] || t->flags[NO_AGENT] || t->flags[HEADLESS] || (skip && *skip) || !strcmp(agent, "none")) return true;
    if (!profile_choose(&wish->profile, agent)) return false;
    profile_ask_version(&wish->profile);
    return true;
}
static char *read_task(const struct typed *t) {
    char *task;
    if (t->flags[ISSUE_BODY]) task = github_issue_body(t->values[ISSUE]);
    else if (!t->given[PROMPT_FILE]) return strdup(t->values[PROMPT]);
    else if (!(task = access(t->values[PROMPT_FILE], R_OK) ? NULL : f_read(t->values[PROMPT_FILE], TASK_LIMIT * 4U))) fprintf(stderr, "Error: prompt file is not readable: %s\n", t->values[PROMPT_FILE]);
    for (size_t length = task ? strlen(task) : 0; length && task[length - 1] == '\n';) task[--length] = '\0';
    return task;
}
static void add_scopes(struct hydra_text *task, const char *scopes, const char *branch) {
    if (!*scopes) return;
    hydra_text_format(task, "%sHydra scope (coordination guidance, not a security boundary):", task->length ? "\n\n" : "");
    for (const char *line = scopes; *line; line += strcspn(line, "\n"), line += *line == '\n') {
        int mode = (int)strcspn(line, "\t"); const char *pattern = line + mode + 1;
        hydra_text_format(task, "\n- %.*s: %.*s", mode, line, (int)strcspn(pattern, "\n"), pattern);
    }
    hydra_text_format(task, "\nDo not modify read-only or out-of-scope paths. Before declaring completion, run: hydra scope check %s", branch);
}
static bool find_task(struct typed *t, struct kept *kept, struct spawn_wish *wish) {
    struct hydra_text whole = {0}; char *task = read_task(t);
    if (!task || !(kept->scopes = hydra_text_take(&t->scopes))) { free(task); return false; }
    hydra_text_add(&whole, task); add_scopes(&whole, kept->scopes, wish->branch);
    free(task);
    if (!(kept->task = hydra_text_take(&whole))) return false;
    if (strlen(kept->task) > TASK_LIMIT) return refuse("task input exceeds 65536 bytes");
    wish->task = kept->task; wish->scopes = kept->scopes;
    return true;
}
static bool make_wish(struct typed *t, struct kept *kept, struct spawn_wish *wish) {
    const char *agent = t->values[PROFILE];
    *wish = (struct spawn_wish){.branch = t->values[BRANCH], .layout = t->given[LAYOUT] ? t->values[LAYOUT] : "default", .group = t->values[GROUP], .after = t->values[AFTER],
        .pull_request = t->values[PULL], .template = t->values[TEMPLATE], .policy = t->given[POLICY] ? t->values[POLICY] : "declared-done", .headless = t->flags[HEADLESS]};
    if (!sources_agree(t) || !options_agree(t) || !words_valid(t) || !find_branch(t, kept, wish) || !read_template(t, kept, wish, &agent)) return false;
    return find_agent(t, wish, agent) && find_task(t, kept, wish) && (!*wish->after || after_valid(wish->branch, wish->after));
}

/* --- afterwards --- */

static const char *near_home(const char *path, char out[F_PATH]) {
    const char *home = getenv("HOME"); size_t length = home ? strlen(home) : 0;
    if (length < 2 || strncmp(path, home, length) || path[length] != '/' || f_format(out, F_PATH, "~%s", path + length)) return path;
    return out;
}
static void say_where(const char *branch, const char *session, const char *agent, const char *verb) {
    struct f_head head; char tree[F_PATH] = "", shown[F_PATH];
    if (f_head_of_branch(branch, &head)) f_record_copy(head.directory, "worktree", tree, sizeof(tree));
    printf("Head '%s' %s; it keeps running in the background.\n  branch:   %s\n  agent:    %s\n", branch, verb, branch, *agent && strcmp(agent, "none") && strcmp(agent, "-") ? agent : "none (plain shell)");
    if (*tree) printf("  worktree: %s\n", near_home(tree, shown));
    printf("  session:  %s (tmux)\nNext:\n  hydra tui                   follow it in the control centre\n  hydra switch %s   attach to its terminal directly\n", session, branch);
}
static bool has_tui(void) {
    char path[F_PATH], *argv[] = {path, (char *)"--version", NULL}, *version = helper_find("hydra-tui", "HYDRA_TUI_BIN", path) ? f_answer_line(argv) : NULL; bool right = version && !strcmp(version, "Hydra TUI " F_VERSION " protocol 2");
    free(version);
    return right;
}
static int show(const char *branch, const char *session, const char *agent, const char *verb, bool attach) {
    char *argv[] = {(char *)f_hydra, (char *)"tui", (char *)"--task", (char *)branch, NULL};
    if (attach) {
        printf("Switching to session '%s'...\n", session);
        if (terminal_show(session)) return 0;
        fprintf(stderr, "Could not attach to session '%s'; the head is still running.\n", session);
    }
    say_where(branch, session, agent, verb);
    if (attach) return 1;
    return has_tui() ? helper_run(argv) : 0;
}
/* Shows the head to a user at a terminal, and says to others what was done. */
static int finish(const char *branch, const char *session, const char *agent, const char *verb, bool attach) {
    const char *stay = getenv("HYDRA_NO_SWITCH");
    if (!strcmp(session, "-")) printf("Headless head '%s' %s (no terminal; use hydra exec --branch %s -- ...)\n", branch, verb, branch);
    else if (stay && *stay) {
        printf("Session '%s' %s (HYDRA_NO_SWITCH set; not attaching)\n", session, verb);
        if (attach) fputs("Note: --attach ignored because HYDRA_NO_SWITCH is set\n", stderr);
    } else if (isatty(STDIN_FILENO) && isatty(STDOUT_FILENO)) return show(branch, session, agent, verb, attach);
    else printf("Session '%s' %s successfully (not switching - not in terminal)\n", session, verb);
    return 0;
}
static void open_pull(const struct start *start) {
    char lock[96], *number; bool kept;
    fprintf(stderr, "Creating draft PR for branch '%s'...\n", start->branch);
    if (!(number = github_pull_create(start->branch, true))) { fputs("Warning: Failed to create PR; the head was still created\n", stderr); return; }
    kept = !f_format(lock, sizeof(lock), "state_%s", start->head.project) && f_lock(lock, "record pull request");
    if (kept) { kept = f_record_put(start->head.directory, "pr", number); f_unlock(lock); }
    fprintf(stderr, kept ? "Created draft PR #%s\n" : "Warning: created draft PR #%s, but it could not be recorded\n", number);
    free(number);
}

/* --- a branch that has a head already --- */

static void state_of(const struct f_head *head, char liveness[32]) {
    struct f_sessions sessions; struct f_lifecycle state;
    f_sessions_load(&sessions, head->project);
    if (!f_lifecycle_load(&state, head, &sessions) || f_copy(liveness, 32, state.liveness)) *liveness = '\0';
    f_lifecycle_free(&state); f_sessions_free(&sessions);
}
static int resume(const struct typed *t, const char *branch, const struct f_head *head) {
    char *argv[] = {(char *)branch, NULL}, session[256], agent[65], tree[F_PATH]; bool headless = f_record_is(head->directory, "terminal-mode", "headless"); int status;
    if (t->flags[DRY_RUN]) {
        f_record_copy(head->directory, "worktree", tree, sizeof(tree));
        printf("Hydra spawn plan (no changes will be made)\n  branch: %s\n  head_id: %s\n  action: resume existing head (same as 'hydra resume %s')\n  worktree: %s\n  terminal_mode: %s\n"
            "  state: create a new instance from durable resume metadata, then emit lifecycle.resumed\n", branch, head->id, branch, *tree ? tree : "-", headless ? "headless" : "interactive");
        return 0;
    }
    if ((status = resume_command(1, argv))) return status;
    f_record_copy(head->directory, "session", session, sizeof(session)); f_record_copy(head->directory, "profile", agent, sizeof(agent));
    return finish(branch, session, agent, "resumed", t->flags[ATTACH]);
}
/* A record outlives hydra kill, so its branch is resumed or another is named. */
static int there_already(const struct typed *t, const char *branch, const struct f_head *head) {
    char liveness[32], session[256];
    state_of(head, liveness);
    if (t->flags[RESUME] && strcmp(liveness, "live")) return resume(t, branch, head);
    f_record_copy(head->directory, "session", session, sizeof(session));
    if (!strcmp(liveness, "live")) fprintf(stderr, "Error: %s is already running%s%s%s. Follow it with 'hydra tui', attach with 'hydra switch %s', or pick a new branch name.\n", branch, *session ? " in session '" : "", session, *session ? "'" : "", branch);
    else if (!strcmp(liveness, "unavailable")) fprintf(stderr, "Error: %s already exists as a headless head without a live owner. Run work with 'hydra exec --branch %s -- <command>', start it again with 'hydra resume %s', or pick a new branch name.\n", branch, branch, branch);
    else fprintf(stderr, "Error: %s was removed earlier. Start it again with 'hydra resume %s', or pick a new branch name.\nNext: hydra spawn %s --resume does the same from this command\n", branch, branch, branch);
    return 1;
}

/* --- all of it --- */

static int run(struct typed *t, const struct spawn_wish *wish) {
    const char *limit = getenv("HYDRA_MAX_SESSIONS"); struct f_head head; struct start start;
    if (!many(t) && f_head_of_branch(wish->branch, &head)) return there_already(t, wish->branch, &head);
    if (t->flags[DRY_RUN]) return spawn_preview(wish) ? 0 : 1;
    if (limit && *limit && strcmp(limit, "0")) fputs("Warning: HYDRA_MAX_SESSIONS is no longer supported and is ignored\nNext: set the host limit with 'hydra admission configure'\n", stderr);
    if (many(t)) return spawn_many(wish, count_of(t), t->values[AGENTS]);
    if (!spawn_head(wish, &start)) return 1;
    if (t->flags[PULL_NEW]) open_pull(&start);
    return finish(wish->branch, start.session, start.profile.name, "created", t->flags[ATTACH]);
}
int spawn_command(int argc, char **argv) {
    struct typed typed = {.scopes = {0}}; struct kept kept = {0}; struct spawn_wish wish; int status;
    (void)setvbuf(stdout, NULL, _IOLBF, 0);
    for (size_t i = 0; i < VALUES; i++) typed.values[i] = "";
    status = read_words(&typed, argc, argv) && make_wish(&typed, &kept, &wish) ? run(&typed, &wish) : 1;
    hydra_text_free(&typed.scopes); kept_free(&kept);
    return status;
}
