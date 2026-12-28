#define _POSIX_C_SOURCE 200809L
#include "fleet/plan/epic.h"
#include "fleet/support/files.h"
#include "fleet/task/task.h"
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

/* The state of an epic's parts is never stored: it is read each time from what
 * was started for a part, its latest plan run, and Git. A run and a launch name
 * their part in the file epic, as "epic<TAB>part". */

const char *epic_state_name(enum epic_state state) {
    static const char *const names[] = {"waiting", "ready", "planning", "proposed", "stopped", "running", "asking", "failed", "merging", "conflict", "done"};
    return names[state];
}

/* The first line of directory/name; "" when there is none. */
static void scalar(const char *directory, const char *name, char *out, size_t size) {
    char *line = f_read_line(directory, name, 4096);
    if (!line || f_copy(out, size, line)) out[0] = '\0';
    free(line);
}
static bool exists(const char *directory, const char *name) {
    char path[F_PATH];
    struct stat info;
    return !f_path(path, sizeof(path), directory, name) && !stat(path, &info);
}

/* The latest run of each part. */
static void find_run(struct epic *epic, const char *runs, const char *name, char created[EPIC_PARTS][EPIC_TEXT]) {
    char run[F_PATH], owner[EPIC_TEXT], when[EPIC_TEXT], *id;
    int i;
    if (strncmp(name, "run_", 4) || f_path(run, sizeof(run), runs, name)) return;
    scalar(run, "epic", owner, sizeof(owner));
    if (!(id = strchr(owner, '\t'))) return;
    *id++ = '\0';
    if (strcmp(owner, epic->id) || (i = plan_index(epic->parts, id)) < 0) return;
    scalar(run, "created-at", when, sizeof(when));
    if (epic->part[i].run[0] && strcmp(when, created[i]) < 0) return;
    (void)f_copy(epic->part[i].run, sizeof(epic->part[i].run), name);
    (void)f_copy(created[i], EPIC_TEXT, when);
}
static void find_runs(struct epic *epic, const char *runs) {
    char created[EPIC_PARTS][EPIC_TEXT] = {{0}};
    DIR *directory = opendir(runs);
    struct dirent *entry;
    if (!directory) return;
    while ((entry = readdir(directory))) find_run(epic, runs, entry->d_name, created);
    closedir(directory);
}

static bool on_branch(const char *worktree, const char *commit) {
    char *argv[] = {"merge-base", "--is-ancestor", (char *)commit, "HEAD", NULL};
    return commit[0] && strspn(commit, "0123456789abcdef") == strlen(commit) && !task_git_ok(worktree, argv);
}

/* Whether a step waits for the user while others may still run. */
static bool asks(const char *run) {
    char steps[F_PATH], step[F_PATH], state[EPIC_TEXT];
    DIR *directory;
    struct dirent *entry;
    bool found = false;
    if (f_path(steps, sizeof(steps), run, "steps") || !(directory = opendir(steps))) return false;
    while (!found && (entry = readdir(directory))) {
        if (entry->d_name[0] == '.' || f_path(step, sizeof(step), steps, entry->d_name)) continue;
        scalar(step, "state", state, sizeof(state));
        found = !strcmp(state, "waiting-approval");
    }
    closedir(directory);
    return found;
}
/* Whether the plan asks something on the computer that does it. */
static bool asks_away(const char *run) { return exists(run, "away/question") && !exists(run, "away/decision"); }

/* A run that succeeded: its commit is on the epic's branch, whoever merged it
 * there, or it still has to be merged. */
static enum epic_state succeeded(struct epic_part *part, const char *run, const char *worktree) {
    char path[F_PATH], commit[65] = "";
    json_object *compiled = f_path(path, sizeof(path), run, "compiled.json") ? NULL : plan_read(path);
    scalar(run, "result-head", part->worker, sizeof(part->worker));
    if (compiled && part->worker[0]) (void)plan_head_commit(run, f_field(compiled, "plan"), part->worker, commit);
    json_object_put(compiled);
    if (on_branch(worktree, commit)) return EPIC_DONE;
    return part->problem[0] ? EPIC_CONFLICT : EPIC_MERGING;
}

/* A run under way whose driver wrote no heartbeat for a while stopped moving:
 * the driver writes one every time it looks at the steps. */
static void stall(struct epic_part *part, const char *run) {
    char beat[EPIC_TEXT], *end = NULL;
    long at, now = (long)time(NULL);
    scalar(run, "heartbeat-at", beat, sizeof(beat));
    at = strtol(beat, &end, 10);
    if (!beat[0] || *end || at <= 0 || now - at < EPIC_STALL_SECONDS) return;
    part->stalled = true;
    part->quiet = now - at;
}

static enum epic_state run_state(struct epic_part *part, const char *run, const char *worktree) {
    char state[EPIC_TEXT];
    scalar(run, "state", state, sizeof(state));
    if (!strcmp(state, "succeeded")) return succeeded(part, run, worktree);
    if (!strcmp(state, "failed") || !strcmp(state, "cancelled") || !strcmp(state, "recovery-required")) return EPIC_FAILED;
    if (!strcmp(state, "waiting-approval") || asks(run) || asks_away(run)) return EPIC_ASKING;
    stall(part, run);
    return EPIC_RUNNING;
}

/* A draft the user has not sent back. */
static bool proposed(const char *planning) {
    char draft[F_PATH], digest[65], returned[EPIC_TEXT];
    if (f_path(draft, sizeof(draft), planning, "draft.json") || f_hash(draft, digest)) return false;
    scalar(planning, "returned", returned, sizeof(returned));
    return strcmp(returned, digest) != 0;
}
/* Whether the draft was published after the run ended. */
static bool draft_after(const char *planning, const char *run) {
    char path[F_PATH];
    struct stat draft, state;
    if (f_path(path, sizeof(path), planning, "draft.json") || stat(path, &draft)) return false;
    return !f_path(path, sizeof(path), run, "state") && !stat(path, &state) && draft.st_mtime >= state.st_mtime;
}

/* A plan that was launched and has no run yet. */
static enum epic_state launch_state(struct epic_part *part, const char *launch) {
    char state[EPIC_TEXT], failure[sizeof(part->problem)], *message;
    scalar(launch, "state", state, sizeof(state));
    scalar(launch, "away/host", part->host, sizeof(part->host));
    if (strcmp(state, "failed") && strcmp(state, "finished")) return EPIC_RUNNING;
    scalar(launch, "failure", failure, sizeof(failure));
    if ((message = strchr(failure, '\t'))) { message++; message[strcspn(message, "\t")] = '\0'; (void)f_copy(part->problem, sizeof(part->problem), message); }
    return EPIC_FAILED;
}

static enum epic_state head_state(struct epic_part *part, const char *project, const char *run) {
    char head[F_PATH], planning[F_PATH], desired[EPIC_TEXT];
    if (f_format(head, sizeof(head), "%s/heads/%s", project, part->head) || f_path(planning, sizeof(planning), head, "planning")) return EPIC_STOPPED;
    if (part->run[0] && !draft_after(planning, run)) return EPIC_FAILED;
    if (proposed(planning)) return EPIC_PROPOSED;
    scalar(head, "desired-state", desired, sizeof(desired));
    return strcmp(desired, "running") ? EPIC_STOPPED : EPIC_PLANNING;
}

/* A milestone is under review, or its review found the epic off course. */
static enum epic_state milestone_state(struct epic_part *part, const char *project) {
    if (part->problem[0]) return EPIC_FAILED;
    return part->head[0] ? head_state(part, project, "") : EPIC_READY;
}

/* The worktree of an epic's branch; "" when it has none. */
static void tree_of(const char *project, const char *directory, char *tree, size_t size) {
    char head[EPIC_TEXT], path[F_PATH];
    tree[0] = '\0';
    scalar(directory, "head", head, sizeof(head));
    if (head[0] && !f_format(path, sizeof(path), "%s/heads/%s", project, head)) scalar(path, "worktree", tree, size);
}

/* A part that is an epic of its own: the user approves that epic, its parts
 * run, and its branch is merged like the result of a plan. */
static enum epic_state child_state(struct epic_part *part, const char *project) {
    char directory[F_PATH], tree[F_PATH];
    struct epic *child;
    enum epic_state state = EPIC_RUNNING;
    if (f_format(directory, sizeof(directory), "%s/epics/%s", project, part->child)) return EPIC_FAILED;
    if (exists(directory, "landed")) return EPIC_DONE;
    if (!exists(directory, "approved.json")) return EPIC_PROPOSED;
    tree_of(project, directory, tree, sizeof(tree));
    if (!tree[0] || !(child = calloc(1, sizeof(*child)))) return EPIC_RUNNING;
    if (epic_load(child, project, part->child, "approved.json", tree)) {
        if (child->done == child->count) state = part->problem[0] ? EPIC_CONFLICT : EPIC_MERGING;
        epic_free(child);
    }
    free(child);
    if (f_format(part->worker, sizeof(part->worker), "%s-epic", part->child)) return EPIC_FAILED;
    return state;
}

/* The epic the part's planning agent published for it, unless the user
 * removed that epic. An epic inside another holds none: one level is enough to
 * reach thousands of plans, and each level asks the user for an approval. */
static void open_child(struct epic_part *part, const char *project, const char *directory, const char *own) {
    char child[F_PATH];
    if (part->planned || part->milestone || exists(directory, "parent")) return;
    scalar(own, "child", part->child, sizeof(part->child));
    if (!part->child[0]) return;
    if (!plan_id(part->child) || f_format(child, sizeof(child), "%s/epics/%s", project, part->child) || exists(child, "removed") || !exists(child, "draft.json")) part->child[0] = '\0';
}

/* What was started last for the part: a launch, a planning head or a run. */
static enum epic_state part_state(struct epic_part *part, const char *project, const char *worktree) {
    char run[F_PATH], launch[F_PATH], accepted[EPIC_TEXT] = "";
    enum epic_state state = part->problem[0] ? EPIC_FAILED : EPIC_READY;
    if (part->milestone) return milestone_state(part, project);
    if (part->child[0]) return child_state(part, project);
    if (f_format(run, sizeof(run), "%s/workflows/runs/%s", project, part->run) ||
        f_format(launch, sizeof(launch), "%s/workflows/launches/%s", project, part->launch)) return EPIC_FAILED;
    if (part->run[0]) {
        /* The user approved the plan itself, not the run that follows it. */
        scalar(run, exists(run, "away/plan") ? "away/plan" : "plan-accepted", accepted, sizeof(accepted));
        scalar(run, "away/host", part->host, sizeof(part->host));
        state = run_state(part, run, worktree);
    }
    if (state == EPIC_DONE) return state;
    if (part->launch[0] && strcmp(part->launch, accepted)) return launch_state(part, launch);
    /* A planning head started after a run failed takes the part over. */
    return part->head[0] && (!part->run[0] || state == EPIC_FAILED) ? head_state(part, project, run) : state;
}

void epic_missing(const struct epic *epic, size_t i, char *out, size_t size) {
    json_object *needs = f_field(json_object_array_get_idx(epic->parts, i), "needs");
    size_t used = 0;
    out[0] = '\0';
    for (size_t j = 0; j < json_object_array_length(needs) && used < size; j++) {
        const char *need = f_text(json_object_array_get_idx(needs, j));
        int at = plan_index(epic->parts, need);
        if (at >= 0 && epic->part[at].state == EPIC_DONE) continue;
        if (!f_format(out + used, size - used, "%s%s", used ? "," : "", need)) used += strlen(out + used);
    }
}

static bool open_epic(struct epic *epic, const char *directory, const char *name) {
    char path[F_PATH];
    if (f_path(path, sizeof(path), directory, name) || !(epic->document = plan_read(path))) return false;
    epic->parts = f_field(epic->document, "parts");
    epic->id = f_string(epic->document, "id");
    epic->goal = f_string(epic->document, "goal");
    if (!epic->id || !epic->goal || !plan_list(epic->parts, 1, EPIC_PARTS)) return false;
    epic->count = json_object_array_length(epic->parts);
    return plan_order(epic->parts, epic->order) == epic->count;
}

/* What a part records of its own: what was started for it, why it could not
 * go on, and that the user called it done. */
static bool open_part(struct epic *epic, size_t i, const char *project, const char *directory) {
    struct epic_part *part = &epic->part[i];
    json_object *source = json_object_array_get_idx(epic->parts, i);
    char own[F_PATH], head[F_PATH];
    part->id = f_string(source, "id");
    part->objective = f_string(source, "objective");
    if (!plan_id(part->id) || !part->objective || f_format(own, sizeof(own), "%s/parts/%s", directory, part->id)) return false;
    part->milestone = json_object_get_boolean(f_field(source, "milestone"));
    part->planned = f_field(source, "plan") && !exists(own, "replan");
    if (part->planned && f_string(f_field(source, "plan"), "host") && strcmp(f_string(f_field(source, "plan"), "host"), "local"))
        (void)f_copy(part->wish, sizeof(part->wish), f_string(f_field(source, "plan"), "host"));
    scalar(own, "retried", part->retried, sizeof(part->retried));
    scalar(own, "head", part->head, sizeof(part->head));
    scalar(own, "launch", part->launch, sizeof(part->launch));
    scalar(own, "problem", part->problem, sizeof(part->problem));
    if (part->head[0] && !f_format(head, sizeof(head), "%s/heads/%s", project, part->head)) scalar(head, "branch", part->branch, sizeof(part->branch));
    open_child(part, project, directory, own);
    part->state = exists(own, "done") ? EPIC_DONE : EPIC_READY;
    return true;
}

/* The commit the worktree is at; "" when Git does not say. */
static void head_commit(const char *worktree, char commit[65]) {
    char *argv[] = {"rev-parse", "--verify", "--quiet", "HEAD^{commit}", NULL};
    struct f_capture cap;
    commit[0] = '\0';
    if (!task_git(worktree, argv, &cap) && !cap.status && cap.out) {
        cap.out[strcspn(cap.out, "\r\n")] = '\0';
        if (strspn(cap.out, "0123456789abcdef") != strlen(cap.out) || f_copy(commit, 65, cap.out)) commit[0] = '\0';
    }
    f_capture_free(&cap);
}

/* What a measurement recorded for a criterion: "pass", or "fail" and why. */
static enum epic_verdict recorded(const char *records, const char *commit, const char *id, char *detail, size_t size) {
    char directory[F_PATH], line[EPIC_TEXT] = "";
    if (detail) detail[0] = '\0';
    if (!commit[0] || f_path(directory, sizeof(directory), records, commit)) return EPIC_UNMEASURED;
    scalar(directory, id, line, sizeof(line));
    if (!strcmp(line, "pass")) return EPIC_PASS;
    if (strncmp(line, "fail", 4)) return EPIC_UNMEASURED;
    if (detail && line[4] == '\t' && f_copy(detail, size, line + 5)) detail[0] = '\0';
    return EPIC_FAIL;
}

/* Whether the measurement of that commit ran these criteria: a changed
 * command, approved since, has no result yet. */
static bool measured_these(const char *records, const char *commit, json_object *list) {
    char directory[F_PATH], path[F_PATH], *text;
    bool same;
    if (!commit[0] || f_path(directory, sizeof(directory), records, commit) || f_path(path, sizeof(path), directory, EPIC_MEASURED_CRITERIA)) return false;
    if (!(text = f_read(path, 1024U * 1024U))) return false;
    same = !strcmp(text, json_object_to_json_string_ext(list, JSON_C_TO_STRING_PLAIN));
    free(text);
    return same;
}

/* The goal's criteria with the results of the latest measurement that ran
 * every one of them, which goal/latest names by its commit. */
static bool open_criteria(struct epic *epic, const char *directory, const char *worktree) {
    json_object *list = f_field(epic->document, "done_when");
    char before[65], head[65];
    if (!list) return true;
    if (!plan_list(list, 1, EPIC_CRITERIA) || f_path(epic->records, sizeof(epic->records), directory, "goal")) return false;
    epic->criteria = json_object_array_length(list);
    scalar(epic->records, "latest", epic->measured, sizeof(epic->measured));
    scalar(epic->records, "before", before, sizeof(before));
    if (!measured_these(epic->records, epic->measured, list)) epic->measured[0] = '\0';
    if (!measured_these(epic->records, before, list)) before[0] = '\0';
    head_commit(worktree, head);
    epic->current = epic->measured[0] && !strcmp(epic->measured, head);
    for (size_t i = 0; i < epic->criteria; i++) {
        struct epic_criterion *criterion = &epic->criterion[i];
        json_object *item = json_object_array_get_idx(list, i);
        criterion->id = f_string(item, "id"); criterion->text = f_string(item, "criterion"); criterion->run = f_field(item, "run");
        if (!plan_id(criterion->id) || !criterion->text || !plan_list(criterion->run, 1, 64)) return false;
        criterion->verdict = recorded(epic->records, epic->measured, criterion->id, criterion->detail, sizeof(criterion->detail));
        criterion->fell = criterion->verdict == EPIC_FAIL && recorded(epic->records, before, criterion->id, NULL, 0) == EPIC_PASS;
        epic->passing += criterion->verdict == EPIC_PASS;
    }
    return true;
}

/* Why a published plan does not start without the user. */
static void held_back(struct epic_part *part, const char *project, const char *directory) {
    char own[F_PATH], planning[F_PATH];
    if (part->state != EPIC_PROPOSED) return;
    if (!f_format(own, sizeof(own), "%s/parts/%s", directory, part->id) && !f_format(planning, sizeof(planning), "%s/heads/%s/planning", project, part->head))
        epic_held(own, planning, part->held, sizeof(part->held));
}

static void find_state(struct epic_part *part, const char *project, const char *worktree, bool landed) {
    /* The user asked for another attempt than the run that failed. */
    if (!strcmp(part->run, part->retried)) part->run[0] = '\0';
    if (part->state != EPIC_DONE) part->state = part_state(part, project, worktree);
    /* An epic lands with every part on its branch. That branch may have no
     * worktree now, and the checkout asked instead may be elsewhere. */
    if (landed && part->state == EPIC_MERGING) part->state = EPIC_DONE;
}

bool epic_load(struct epic *epic, const char *project, const char *id, const char *name, const char *worktree) {
    char directory[F_PATH], runs[F_PATH], missing[EPIC_TEXT];
    bool landed;
    memset(epic, 0, sizeof(*epic));
    if (!plan_id(id) || f_copy(epic->project, F_PATH, project) || f_copy(epic->tree, F_PATH, worktree) || f_format(directory, sizeof(directory), "%s/epics/%s", project, id) || f_copy(epic->directory, F_PATH, directory) || f_path(runs, sizeof(runs), project, "workflows/runs") ||
        !open_epic(epic, directory, name)) return false;
    for (size_t i = 0; i < epic->count; i++) if (!open_part(epic, i, project, directory)) return false;
    if (!open_criteria(epic, directory, worktree)) return false;
    find_runs(epic, runs);
    landed = exists(directory, "landed");
    for (size_t i = 0; i < epic->count; i++) {
        struct epic_part *part = &epic->part[i];
        find_state(part, project, worktree, landed);
        epic->done += part->state == EPIC_DONE;
        held_back(part, project, directory);
    }
    epic->plans = epic_plans_allowed(directory);
    epic->plans_left = epic_plans_left(directory);
    for (size_t i = 0; i < epic->count; i++) {
        epic_missing(epic, i, missing, sizeof(missing));
        if (epic->part[i].state == EPIC_READY && missing[0]) epic->part[i].state = EPIC_WAITING;
    }
    return true;
}

void epic_free(struct epic *epic) { json_object_put(epic->document); epic->document = NULL; }
