#define _XOPEN_SOURCE 700
#include "fleet/upkeep/upkeep.h"
#include "fleet/agent/agent.h"
#include "fleet/head/head.h"
#include "fleet/head/helper.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/process.h"
#include "fleet/worktree/leftover.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* errors keep Hydra from working; issues are what --fix takes care of. */
struct health { bool fix, permissions; size_t errors, issues, dead, leftover, stale; };

/* --- the installation --- */

static const char *set_or(const char *name, const char *other) { const char *value = getenv(name); return value && *value ? value : other; }
static bool file_in(const char *directory, const char *name) { return *directory && f_record_file(directory, name); }
static const char *layout(const char *root, const char *binaries, const char *libraries) {
    char own[F_PATH];
    if (*root && !f_path(own, sizeof(own), root, "lib") && !strcmp(own, libraries)) return "HYDRA_ROOT override";
    if (file_in(binaries, "../lib/cli.sh")) return "source checkout";
    return file_in(binaries, "../lib/hydra/cli.sh") ? "PREFIX install" : "unknown";
}
static void installation(struct health *health) {
    const char *root = set_or("HYDRA_ROOT", ""), *libraries = set_or("HYDRA_LIB_DIR", ""), *binaries = set_or("HYDRA_BIN_DIR", "");
    printf("Installation:\n  Binary: %s\n  Libraries: %s\n", f_hydra, *libraries ? libraries : "unknown");
    if (*root) printf("  HYDRA_ROOT: %s\n", root);
    printf("  Layout: %s\n", layout(root, binaries, libraries));
    if (file_in(libraries, "cli.sh") && !access(f_hydra, R_OK)) { say_ok("Install and library paths resolve"); return; }
    say_failure("The hydra command or its library directory is missing or incomplete");
    say_next("run bin/hydra from a source checkout, set HYDRA_ROOT, or reinstall with PREFIX=$HOME/.local ./install.sh");
    health->errors++;
}

/* --- what it needs --- */

static bool any_interactive(void) {
    struct f_heads heads; bool any = false;
    if (f_heads_load(&heads)) for (size_t i = 0; !any && i < heads.count; i++) any = f_head_listed(&heads.rows[i]) && !f_record_is(heads.rows[i].head.directory, "terminal-mode", "headless");
    f_heads_free(&heads);
    return any;
}
static void tmux(struct health *health) {
    char *argv[] = {(char *)"tmux", (char *)"-V", NULL}, *version = f_answer_line(argv);
    if (version && atoi(version + strcspn(version, "0123456789")) >= 3) say_ok("%s (supports interactive terminals)", version);
    else if (any_interactive()) {
        say_failure("Interactive heads require tmux 3.0 or newer");
        say_next("install or upgrade tmux, then re-run hydra doctor");
        health->errors++;
    } else {
        say_note("Interactive terminals unavailable; headless execution does not require tmux");
        say_next("install tmux 3.0 or newer to use interactive spawn and attach");
    }
    free(version);
}
static void programs(struct health *health) {
    char *argv[] = {(char *)"git", (char *)"--version", NULL}, *version, helper[F_PATH];
    puts("\nDependencies:");
    tmux(health);
    say_ok("hydra-fleet helper: %s (workflows available)", helper_find("hydra-fleet", "HYDRA_FLEET_BIN", helper) ? helper : "in use");
    if ((version = f_answer_line(argv)) && *version) say_ok("%s", version);
    else { say_failure("git is not installed"); say_next("install git, then re-run hydra doctor"); health->errors++; }
    free(version);
}

/* --- state --- */

static void state(struct health *health) {
    static const char *const common[] = {"rev-parse", "--git-common-dir", NULL};
    char *git = git_answer(NULL, common), *real = git ? realpath(git, NULL) : NULL, repository[F_PATH] = "", project[64], directory[F_PATH]; struct f_heads heads; size_t active = 0;
    puts("\nState:");
    if (!access(f_home, W_OK)) say_ok("HYDRA_HOME writable: %s", f_home);
    else { say_failure("HYDRA_HOME is not writable: %s", f_home); say_next("export HYDRA_HOME=\"$HOME/.hydra\" and ensure that directory is writable"); health->errors++; }
    if (real && f_path(repository, sizeof(repository), real, "hydra")) *repository = '\0';
    free(git); free(real);
    if (!state_private(repository, health->permissions)) health->errors++;
    if (!f_project_directory(directory, project)) { say_note("No state file (this is normal for new installations)"); return; }
    if (f_heads_load(&heads)) for (size_t i = 0; i < heads.count; i++) active += f_head_listed(&heads.rows[i]);
    f_heads_free(&heads);
    say_ok("State v2 project exists: %s", directory);
    printf("    Active heads: %zu\n", active);
}
static void repository(void) {
    static const char *const top[] = {"rev-parse", "--show-toplevel", NULL}; char *root, *name;
    puts("\nRepository:");
    if (!(root = git_answer(NULL, top))) {
        say_note("Not in a git repository");
        say_next("cd into a git repo, or create a throwaway repo (see README Quick Start)");
        return;
    }
    say_ok("Git repository: %s", root);
    if ((name = strrchr(root, '/'))) name[name == root] = '\0';
    if (!access(root, W_OK)) say_ok("Worktree parent writable: %s", root);
    else {
        say_warning("Worktree parent is not writable: %s", root);
        say_next("run hydra spawn from a repository whose parent is writable (see README Quick Start)");
    }
    free(root);
}

/* --- agents --- */

static bool installed(const char *executable) {
    char *path = agent_executable(executable, false); const bool found = path != NULL;
    free(path);
    return found;
}
static bool agent_there(const char *name) {
    json_object *profile = agent_profile(name); const char *executable = f_string(profile, "executable"); const bool there = executable && installed(executable);
    json_object_put(profile);
    return there;
}
static void agents(void) {
    struct hydra_text found = {0}; const char *name; char *text;
    puts("\nAgents:");
    for (size_t i = 0; (name = agent_builtin_name(i)); i++) if (agent_there(name)) hydra_text_format(&found, "%s%s", found.length ? ", " : "", name);
    /* Pi is no built-in profile, so it is looked up by its executable. */
    if (installed("pi")) hydra_text_format(&found, "%spi", found.length ? ", " : "");
    text = hydra_text_take(&found);
    if (text && *text) say_ok("Detected: %s", text);
    else say_note("No coding agent found on PATH. Install Claude Code or Codex, or start a plain terminal task with 'hydra spawn <branch> --no-agent'.");
    free(text);
}

/* --- speed --- */

static void speed(void) {
    char *argv[] = {(char *)f_hydra, (char *)"version", NULL}; struct f_capture cap = {0}; const long start = f_milliseconds(); const bool ran = !f_run(argv, NULL, 0, 30, &cap) && !cap.status;
    puts("\nPerformance:");
    if (ran) printf("  Command dispatch: %ldms\n", f_milliseconds() - start);
    else say_warning("hydra version did not run");
    f_capture_free(&cap);
}

/* --- what was left behind --- */

static void dead_heads(struct health *health) {
    struct f_heads heads;
    if (f_heads_load(&heads)) for (size_t i = 0; i < heads.count; i++) health->dead += f_head_listed(&heads.rows[i]) && head_lost(heads.rows[i].branch);
    f_heads_free(&heads);
    if (!health->dead) { say_ok("No dead sessions"); return; }
    say_warning("Dead sessions: %zu (run 'hydra regenerate' to restore)", health->dead);
    say_next("hydra regenerate   or   hydra doctor --fix");
    health->issues++;
}
static void leftover_worktrees(struct health *health) {
    struct leftovers left; char *summary;
    if (leftovers_load(&left)) health->leftover = left.count;
    if (!health->leftover) { say_ok("No leftover worktrees"); leftovers_free(&left); return; }
    leftovers_measure(&left);
    summary = leftovers_summary(&left);
    say_warning("%s", summary ? summary : "leftover worktrees");
    free(summary);
    for (size_t i = 0; i < left.count; i++) leftover_print(&left.rows[i], "         - ");
    leftovers_free(&left);
    say_next("hydra gc --policy orphaned --dry-run   then   hydra gc --policy orphaned --apply");
    puts("         Branches are kept; worktrees with uncommitted changes need --include-dirty.");
    health->issues++;
}
static void locks(struct health *health) {
    struct f_names names;
    if (locks_stale(&names)) health->stale = names.count;
    f_names_free(&names);
    if (health->stale) {
        say_warning("Stale locks: %zu (run 'hydra cleanup' to remove)", health->stale);
        say_next("hydra cleanup   or   hydra doctor --fix");
        health->issues++;
    } else say_ok("No stale locks");
    if (locks_ownerless(&names) && names.count) {
        say_warning("Locks without an owner: %zu. Commands that need them fail.", names.count);
        for (size_t i = 0; i < names.count; i++) printf("         - %s\n", names.names[i]);
        say_next("when no hydra command is running, remove these directories with rm -r");
        health->issues++;
    }
    f_names_free(&names);
}

/* --- hydra doctor --- */

static void fix(const struct health *health) {
    char *regenerate[] = {(char *)f_hydra, (char *)"regenerate", NULL}, *cleanup[] = {(char *)f_hydra, (char *)"cleanup", (char *)"--auto", NULL};
    printf("[INFO] Found %zu consistency issue(s). Auto-fixing...\n\n", health->issues);
    if (health->dead) { puts("Regenerating dead sessions..."); (void)helper_run(regenerate); putchar('\n'); }
    if (health->leftover || health->stale) { puts("Cleaning up..."); (void)helper_run(cleanup); putchar('\n'); }
    puts("[OK] Auto-fix complete. Run 'hydra doctor' again to verify.");
}
static bool verdict(const struct health *health) {
    putchar('\n');
    if (health->errors) printf("[FAIL] Found %zu issue(s). See Next: lines above for recovery.\n", health->errors);
    else if (!health->issues) puts("[OK] All checks passed! Hydra is ready to use.");
    else if (health->fix) fix(health);
    else printf("[WARN] Found %zu consistency issue(s). Run 'hydra doctor --fix' to auto-fix.\n", health->issues);
    return !health->errors;
}
int doctor_command(int argc, char **argv) {
    const struct f_caller by = {.command = "doctor"}; struct health health = {0};
    const struct f_option options[] = {{.name = "--fix", .flag = &health.fix}, {.name = "-f", .flag = &health.fix}, {.name = "--fix-permissions", .flag = &health.permissions}, {.name = NULL}};
    if (!f_options(&by, options, argc, argv)) return 1;
    puts("Hydra Doctor - System Health Check\n=================================\n");
    installation(&health); programs(&health); state(&health); repository(); agents(); speed();
    puts("\nConsistency Checks:");
    dead_heads(&health); leftover_worktrees(&health); locks(&health);
    return verdict(&health) ? 0 : 1;
}
