#define _XOPEN_SOURCE 700
#include "fleet/epics/epics.h"
#include "fleet/land/merge.h"
#include "fleet/launch/launch.h"
#include "fleet/planning/planning.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* hydra goal: standing goals. A goal is something that has to stay true of the
 * project, with criteria that carry commands, as the goal of an epic has them.
 * Hydra measures them on a timer on the commit the user's checkout is at, and
 * an agent starts when one fails, through a wake named goal-<name>. Records
 * are in the project's state directory, goals/<name>/: goal.json, every, and
 * after a measurement latest ("commit<TAB>branch<TAB>time"), event (what the
 * wake reads; empty when the goal holds) and goal/<commit>/ with the results.
 * What is checked and printed is in src/fleet/plan/epic_standing.c. */

#define NAME_LIMIT 40U
#define FORGET_TRIES 6000L
#define TIMER_TRIES 20L

struct goal { const struct f_caller *by; char name[NAME_LIMIT + 1], directory[F_PATH]; };
static bool goal_name(const char *name) {
    const size_t length = strlen(name);
    return length && length <= NAME_LIMIT && *name >= 'a' && *name <= 'z' && strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789-") == length && name[length - 1] != '-' && !strstr(name, "--");
}
static bool goal_at(struct goal *goal, struct f_caller *by, const char *name) {
    goal->by = by;
    if (!goal_name(name)) return epic_misused(by, "a goal has a name of 1 to %u lowercase letters, digits and single hyphens that starts with a letter", NAME_LIMIT);
    return f_caller_project(by) && !f_copy(goal->name, sizeof(goal->name), name) && !f_format(goal->directory, F_PATH, "%s/goals/%s", by->records, name);
}
static bool goal_known(struct goal *goal, struct f_caller *by, const char *name) {
    return goal_at(goal, by, name) && (f_record_file(goal->directory, "goal.json") || f_say_no(by, "goal_not_found", "see hydra goal list", "there is no goal named %s", name));
}
static bool lock_name(const struct goal *goal, char lock[256]) { return !f_format(lock, 256, "goal_%s_%s", goal->by->project, goal->name); }

/* --- measuring --- */

/* Only the latest measurement is kept. */
static void drop_others(const char *goal, const char *commit) {
    struct f_names names; char old[F_PATH];
    if (!f_names_load(&names, goal, "")) return;
    for (size_t i = 0; i < names.count; i++)
        if (strcmp(names.names[i], commit) && strcmp(names.names[i], "tree") && !f_path(old, sizeof(old), goal, names.names[i])) (void)f_remove_tree(old);
    f_names_free(&names);
}
/* What the wake reads: the event, or nothing when the goal holds. */
static bool event_saved(const struct goal *goal, const struct standing *standing, const struct standing_measured *at) {
    char path[F_PATH], *line = NULL; bool saved;
    if (!standing_event(standing, at, goal->name, &line)) return false;
    saved = line ? f_record_put(goal->directory, "event", line) : !f_path(path, sizeof(path), goal->directory, "event") && !f_write(path, "", 0, true);
    free(line);
    return saved;
}
static bool latest_saved(const struct goal *goal, const struct standing_measured *at) {
    char line[400];
    return !f_format(line, sizeof(line), "%s\t%s\t%lld", at->commit, at->branch, (long long)at->time) && f_record_put(goal->directory, "latest", line);
}
/* The results of the measurement before stay until this one is complete. */
static bool measure_at(const struct goal *goal, const struct standing *standing, struct standing_measured *at, const char *results) {
    char fresh[F_PATH];
    if (f_format(fresh, sizeof(fresh), "%s/.measuring", results) || f_format(at->records, F_PATH, "%s/%s", results, at->commit)) return false;
    if (!epic_measure_commit(&(struct epic_measure){goal->by, goal->directory, fresh, at->commit, standing->document}) || (f_record_directory(at->records, ".") && f_remove_tree(at->records)) || rename(fresh, at->records)) return false;
    at->time = (int64_t)time(NULL);
    if (!event_saved(goal, standing, at) || !latest_saved(goal, at)) return false;
    drop_others(results, at->commit);
    return true;
}
static bool measure_held(const struct goal *goal) {
    char root[F_PATH], results[F_PATH], file[F_PATH], commit[COMMIT]; struct standing_measured at = {0}; struct standing standing = {0}; bool done;
    /* The goal may have been removed while this waited. */
    if (!f_record_file(goal->directory, "goal.json")) return true;
    if (!epic_checkout(goal->by, root) || !commit_of(root, "HEAD", commit) || f_copy(at.commit, sizeof(at.commit), commit) || f_path(results, sizeof(results), goal->directory, "goal") || f_mkdirs(results) || f_path(file, sizeof(file), goal->directory, "goal.json") || !standing_open(&standing, file)) return false;
    branch_of(root, at.branch, sizeof(at.branch));
    if (!*at.branch) (void)f_copy(at.branch, sizeof(at.branch), "no branch");
    done = measure_at(goal, &standing, &at, results);
    standing_close(&standing);
    return done;
}
/* Runs the criteria's commands on the commit the user's checkout is at. False
 * also when another measurement still runs after so many tries. */
static bool measure(const struct goal *goal, long tries) {
    char lock[256]; bool done;
    epic_own_environment();
    if (!lock_name(goal, lock) || !f_lock_tries(lock, "measure a standing goal", tries)) return false;
    done = measure_held(goal);
    f_unlock(lock);
    return done;
}
/* Removes the records of a goal and the checkout it was measured in. A
 * measurement that runs is waited for, or it would write them again. */
static bool forget(const struct goal *goal) {
    char lock[256], root[F_PATH], tree[F_PATH]; bool gone, inside;
    if (!lock_name(goal, lock) || !f_lock_tries(lock, "remove a standing goal", FORGET_TRIES)) return false;
    inside = epic_checkout(goal->by, root) && !f_path(tree, sizeof(tree), goal->directory, "goal/tree");
    if (inside) (void)git_run(root, -1, (const char *const[]){"worktree", "remove", "--force", tree, NULL});
    gone = !f_remove_tree(goal->directory);
    if (inside) (void)git_run(root, -1, (const char *const[]){"worktree", "prune", NULL});
    f_unlock(lock);
    return gone;
}

/* --- add --- */

struct adding { const char *words[2], *every, *profile; bool install; };
static bool refused(const char *what, json_object *answer) {
    if (!answer) return false;
    fprintf(stderr, "%s\n", what);
    plan_diagnostics_print(answer, stderr);
    json_object_put(answer);
    return true;
}
/* The goal's records, made aside so that they appear at once. */
static bool records_made(const struct goal *goal, const struct adding *adding, const char *scratch) {
    char heads[F_PATH], policy[F_PATH]; json_object *kept = NULL, *rules; bool good = !refused("The goal was not added:", standing_read(adding->words[1], &kept));
    good = good && !f_path(heads, sizeof(heads), goal->by->records, "heads/") && plan_head_policy(heads, scratch, false) && !f_path(policy, sizeof(policy), scratch, "policy.json");
    if (good) {
        rules = plan_read(policy);
        good = !refused("The goal was not added; its criteria do not pass the project's plan policy:", epic_criteria_refused(kept, rules));
        json_object_put(rules);
        epic_forget(scratch, "policy.json");
    }
    good = good && ((f_record_put(scratch, "goal.json", json_object_to_json_string_ext(kept, JSON_C_TO_STRING_PLAIN)) && f_record_put(scratch, "every", adding->every) && !rename(scratch, goal->directory)) || f_say_failed(goal->by));
    json_object_put(kept);
    return good;
}
/* The wake checks once when it is added, which starts the first measurement. */
static int add_wake(void *context) {
    char *const *argv = context;
    execvp(argv[0], argv);
    return 127;
}
static bool wake_added(const struct goal *goal, const struct adding *adding) {
    struct hydra_text check = {0}, task = {0}; char wake[NAME_LIMIT + 8], log[F_PATH], *command = NULL, *quoted = f_quote(f_hydra), *work, *why, *argv[20]; size_t at = 0; bool added;
    hydra_text_format(&check, "%s goal --events %s", quoted ? quoted : "hydra", goal->name);
    hydra_text_format(&task, "The standing goal %s of this repository does not hold any more. Hydra measures it every %s, and the event below names the criteria that fail and their commands. First run hydra goal status %s: when every criterion holds again, say so and stop. Otherwise find out why they fail. Change nothing yourself. Publish a plan that makes them hold again with hydra plan propose, or an epic with hydra epic propose when it takes several plans, and use the failing commands as its checks. The user approves it.",
        goal->name, adding->every, goal->name);
    command = hydra_text_take(&check); work = hydra_text_take(&task);
    if (!command || !work || !quoted || f_format(wake, sizeof(wake), "goal-%s", goal->name) || f_path(log, sizeof(log), goal->directory, "wake.log")) { free(command); free(work); free(quoted); return false; }
    argv[at++] = (char *)f_hydra; argv[at++] = (char *)"wake"; argv[at++] = (char *)"add"; argv[at++] = wake; argv[at++] = (char *)"--check"; argv[at++] = command; argv[at++] = (char *)"--every"; argv[at++] = (char *)adding->every;
    if (adding->install) argv[at++] = (char *)"--install";
    if (*adding->profile) { argv[at++] = (char *)"--profile"; argv[at++] = (char *)adding->profile; }
    argv[at++] = (char *)"--at-once"; argv[at++] = (char *)"1"; argv[at++] = (char *)"--do"; argv[at++] = work; argv[at] = NULL;
    if ((added = !epic_apart(log, add_wake, argv))) epic_forget(goal->directory, "wake.log");
    else {
        why = epic_error_text(log);
        (void)forget(goal);
        (void)f_say_no(goal->by, "wake_failed", "run hydra goal --help", "the goal was not added: %s", why ? why : "its timer could not be set up");
        free(why);
    }
    free(command); free(work); free(quoted);
    return added;
}
static bool can_add(struct goal *goal, struct f_caller *by, const struct adding *adding) {
    char next[200]; const char *name = adding->words[0];
    if (!f_by_user(by, "set up a standing goal", "add it from your own terminal")) return false;
    if (!*adding->words[1]) return epic_misused(by, "add needs a name and the file of the goal");
    if (!*adding->every) return epic_misused(by, "--every says how often the goal is measured, such as 1h, and is required");
    if (!goal_at(goal, by, name)) return false;
    if (f_present(goal->directory) == F_MISSING) return true;
    if (f_format(next, sizeof(next), "see hydra goal status %s, or remove it with hydra goal remove %s", name, name)) *next = '\0';
    return f_say_no(by, "already_exists", next, "a goal named %s exists already", name);
}
static int add(struct f_caller *by, int argc, char **argv) {
    struct adding adding = {.words = {"", ""}, .every = "", .profile = ""}; struct goal goal; char goals[F_PATH], scratch[F_PATH]; bool made;
    const struct f_option options[] = {{.name = "--every", .text = &adding.every}, {.name = "--profile", .text = &adding.profile}, {.name = "--install", .flag = &adding.install}, {.name = NULL}};
    if (!epic_words(by, &(struct epic_words){options, adding.words, 2, "add takes a name and one file"}, argc, argv) || !can_add(&goal, by, &adding)) return 1;
    if (f_path(goals, sizeof(goals), by->records, "goals") || !plan_scratch(goals, ".add.XXXXXX", scratch)) return f_say_failed(by) ? 0 : 1;
    if (!(made = records_made(&goal, &adding, scratch))) (void)f_remove_tree(scratch);
    if (!made || !wake_added(&goal, &adding)) return 1;
    printf("Goal %s added. Hydra measures it every %s on the commit your checkout is at, and starts an agent when a criterion fails.\n", goal.name, adding.every);
    if (!adding.install) printf("No timer runs it yet: hydra schedule install wake-goal-%s\n", goal.name);
    printf("The first measurement runs now: hydra goal status %s\n", goal.name);
    return 0;
}

/* --- status and list --- */

static void latest_of(const struct goal *goal, struct standing_measured *at) {
    char line[400], *branch, *when;
    *at = (struct standing_measured){0};
    f_record_copy(goal->directory, "latest", line, sizeof(line));
    if (!(branch = strchr(line, '\t')) || !(when = strchr(branch + 1, '\t'))) return;
    *branch++ = '\0'; *when++ = '\0';
    if (f_copy(at->commit, sizeof(at->commit), line) || f_copy(at->branch, sizeof(at->branch), branch) || f_format(at->records, F_PATH, "%s/goal/%s", goal->directory, line)) *at = (struct standing_measured){0};
    else at->time = strtoll(when, NULL, 10);
}
static void say_age(int64_t seconds) {
    static const struct { int64_t under, unit; const char *name; } ages[] = {{7200, 60, "minutes"}, {172800, 3600, "hours"}, {INT64_MAX, 86400, "days"}}; size_t i = 0;
    if (seconds < 120) { printf("just now"); return; }
    while (seconds >= ages[i].under) i++;
    printf("%lld %s ago", (long long)(seconds / ages[i].unit), ages[i].name);
}
static void say_measured(const struct standing *standing, const struct standing_measured *at) {
    if (!*at->commit) { puts("Not measured yet."); return; }
    printf("Measured "); say_age((int64_t)time(NULL) - at->time);
    printf(" on %s at commit %.12s: %zu of %zu criteria hold\n", at->branch, at->commit, standing_passing(standing, at->records), standing->count);
}
static bool open_goal(const struct goal *goal, struct standing *standing) {
    char file[F_PATH];
    return (!f_path(file, sizeof(file), goal->directory, "goal.json") && standing_open(standing, file)) || f_say_no(goal->by, "goal_not_found", "see hydra goal list", "the records of the goal %s are damaged", goal->name);
}
static bool print_goal(const struct goal *goal) {
    struct standing standing = {0}; struct standing_measured at; char every[32];
    if (!open_goal(goal, &standing)) return false;
    latest_of(goal, &at); f_record_copy(goal->directory, "every", every, sizeof(every));
    printf("Goal %s: ", goal->name); epic_line(standing.goal, EPIC_GOAL_LIMIT);
    printf("\nMeasured every %s. Its timer and the agents it started: hydra wake status goal-%s\n", every, goal->name);
    say_measured(&standing, &at);
    standing_print(&standing, at.records);
    standing_close(&standing);
    return true;
}
static int status(struct f_caller *by, int argc, char **argv) {
    const char *name = ""; bool json = false; struct goal goal; struct standing standing = {0}; struct standing_measured at; char every[32]; json_object *answer; int code;
    const struct f_option options[] = {{.name = "--json", .flag = &json}, {.name = "-j", .flag = &json}, {.name = NULL}};
    if (!epic_words(by, &(struct epic_words){options, &name, 1, "status takes one goal"}, argc, argv) || !goal_known(&goal, by, name)) return 1;
    if (!json) return print_goal(&goal) ? 0 : 1;
    if (!open_goal(&goal, &standing)) return 1;
    latest_of(&goal, &at); f_record_copy(goal.directory, "every", every, sizeof(every));
    code = f_emit(answer = standing_json(&standing, &at, goal.name, every));
    json_object_put(answer); standing_close(&standing);
    return code;
}
static void list_row(const struct goal *goal, size_t before) {
    struct standing standing = {0}; struct standing_measured at;
    if (goal->by->json) { printf("%s\"%s\"", before ? "," : "", goal->name); return; }
    if (!open_goal(goal, &standing)) return;
    latest_of(goal, &at);
    printf("Goal %s: ", goal->name); epic_line(standing.goal, EPIC_GOAL_LIMIT); putchar('\n');
    say_measured(&standing, &at);
    standing_close(&standing);
}
static bool listed(struct goal *goal, struct f_caller *by, const char *name) {
    return goal_name(name) && goal_at(goal, by, name) && f_record_file(goal->directory, "goal.json");
}
static int list(struct f_caller *by, int argc, char **argv) {
    char goals[F_PATH]; struct f_names names; struct goal goal; size_t count = 0;
    f_caller_json(by, &argc, argv);
    if (argc) return epic_misused(by, "list takes no arguments") ? 0 : 1;
    if (!f_caller_project(by) || f_path(goals, sizeof(goals), by->records, "goals") || !f_names_load(&names, goals, "")) return 1;
    if (by->json) { f_say_data(by, "list"); printf("{\"goals\":["); }
    for (size_t i = 0; i < names.count; i++) {
        if (!listed(&goal, by, names.names[i])) continue;
        list_row(&goal, count++);
    }
    f_names_free(&names);
    if (by->json) puts("]}}");
    else if (!count) puts("No standing goals. Add one with hydra goal add; see hydra goal --help");
    return 0;
}

/* --- check, remove and what the wake calls --- */

static int check(struct f_caller *by, int argc, char **argv) {
    struct goal goal; char see[F_PATH + 40];
    if (argc != 1) return epic_misused(by, "check takes one goal") ? 0 : 1;
    if (!goal_known(&goal, by, argv[0])) return 1;
    /* A measurement under way is waited for, for as long as its checks may take. */
    if (measure(&goal, EPIC_MEASURE_TRIES)) return print_goal(&goal) ? 0 : 1;
    if (f_format(see, sizeof(see), "see the files in %s/goal", goal.directory)) *see = '\0';
    return f_say_no(by, "not_measured", see, "the criteria of the goal could not all be run") ? 0 : 1;
}
static int remove_goal(struct f_caller *by, int argc, char **argv) {
    struct goal goal; char wake[NAME_LIMIT + 8], *answer = NULL; struct f_caller quiet;
    if (argc != 1) return epic_misused(by, "remove takes one goal") ? 0 : 1;
    if (!f_by_user(by, "remove a standing goal", "remove it from your own terminal") || !goal_known(&goal, by, argv[0]) || f_format(wake, sizeof(wake), "goal-%s", goal.name)) return 1;
    quiet = *by; quiet.quiet = true;
    /* Its wake may be gone already. */
    if (f_caller_hydra(&quiet, (const char *const[]){"wake", "remove", wake, NULL}, &answer)) free(answer);
    if (!forget(&goal)) return f_say_no(by, "busy", "try again when hydra goal status shows the result", "the goal %s is being measured", goal.name) ? 0 : 1;
    printf("Removed the goal %s, its timer and its measurements. Heads its agents work in are kept.\n", goal.name);
    return 0;
}
/* --events <name>: what the wake of the goal reads at each check. It prints
 * the event of the latest measurement, and starts the next one in a process of
 * its own, because a check has two minutes and the commands may take longer. */
static int events(struct f_caller *by, int argc, char **argv) {
    struct goal goal; char path[F_PATH], *event;
    if (argc != 1) return 2;
    if (!goal_known(&goal, by, argv[0])) return 1;
    if (!f_path(path, sizeof(path), goal.directory, "event") && (event = f_read(path, F_LIMIT))) { fputs(event, stdout); free(event); }
    epic_detached(by, (const char *const[]){"goal", "--measure", goal.name, NULL});
    return 0;
}
static int measure_apart(struct f_caller *by, int argc, char **argv) {
    struct goal goal;
    if (argc != 1) return 2;
    return goal_known(&goal, by, argv[0]) && measure(&goal, TIMER_TRIES) ? 0 : 1;
}

int goal_command(int argc, char **argv) {
    static const struct { const char *name; int (*run)(struct f_caller *by, int argc, char **argv); } actions[] = {
        {"add", add}, {"list", list}, {"status", status}, {"check", check}, {"remove", remove_goal}, {"--events", events}, {"--measure", measure_apart}};
    struct f_caller by = {.command = "goal"}; int code;
    if (!argc) return f_say_no(&by, "invalid_arguments", "run hydra goal --help", "name an action, such as list") ? 0 : 1;
    for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) {
        if (strcmp(argv[0], actions[i].name)) continue;
        code = actions[i].run(&by, argc - 1, argv + 1);
        return f_stopped ? 128 + f_stopped : code;
    }
    return f_say_no(&by, "invalid_arguments", "run hydra goal --help", "unknown goal command '%s'", argv[0]) ? 0 : 1;
}
