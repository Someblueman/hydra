#include "fleet/review_result.h"
#include "fleet/plan/plan_push.h"
#include "fleet/review_contract.h"
#include "fleet/task/task.h"
#include "fleet/review_result_internal.h"
#include <dirent.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* The commits and the diff of a result under review. */

static char *git_text(const char *repo, char *const args[], size_t limit)
{
    char *argv[16];
    size_t n = 0;
    struct f_capture capture = {0};
    char *text = NULL;
    argv[n++] = "git";
    argv[n++] = "-C";
    argv[n++] = (char *)repo;
    argv[n++] = "-c";
    argv[n++] = "core.quotepath=off";
    while (*args && n < 15)
        argv[n++] = *args++;
    argv[n] = NULL;
    if (review_git_hermetic() && !f_run(argv, NULL, 0, 30, &capture) && !capture.status && capture.out) {
        if (capture.out_bytes > limit)
            capture.out[limit] = 0;
        text = capture.out;
        capture.out = NULL;
    }
    f_capture_free(&capture);
    return text;
}

/* Heads are matched by their recorded branch; the base is the commit the head
 * was created from. Both come from state v2, never from the caller. */
static bool head_for_branch(const char *project, const char *branch, char head[F_PATH])
{
    char heads[F_PATH];
    DIR *dir;
    struct dirent *entry;
    bool found = false;
    if (!branch || f_path(heads, sizeof(heads), project, "heads") || !(dir = opendir(heads)))
        return false;
    while (!found && (entry = readdir(dir))) {
        char *value;
        if (strncmp(entry->d_name, "head_", 5) || f_path(head, F_PATH, heads, entry->d_name))
            continue;
        value = review_scalar(head, "branch");
        found = value && !strcmp(value, branch);
        free(value);
    }
    closedir(dir);
    return found;
}

/* Split one "commit<TAB>time<TAB>author<TAB>subject" log line in place. */
static bool commit_fields(char *line, char *fields[4])
{
    char *cursor = line;
    size_t i;
    for (i = 0; i < 4 && cursor; i++) {
        fields[i] = cursor;
        cursor = i < 3 ? strchr(cursor, '\t') : NULL;
        if (cursor)
            *cursor++ = 0;
    }
    return i == 4;
}

static json_object *commit_rows(const char *repo, const char *range, long long finished)
{
    char *args[] = {"log", "--no-color", "--format=%h%x09%ct%x09%an%x09%s", "-n", "51", (char *)range, NULL};
    char *text = git_text(repo, args, 64U * 1024U), *line, *save = NULL;
    json_object *rows = json_object_new_array();
    for (line = text ? strtok_r(text, "\n", &save) : NULL; line && rr_length(rows) < RR_COMMITS;
         line = strtok_r(NULL, "\n", &save)) {
        char *fields[4];
        json_object *row;
        if (!commit_fields(line, fields))
            continue;
        row = json_object_new_object();
        f_string_add(row, "commit", fields[0]);
        f_string_add(row, "author", fields[2]);
        f_string_add(row, "subject", fields[3]);
        f_int_add(row, "time", strtoll(fields[1], NULL, 10));
        json_object_object_add(row, "after_step",
                               json_object_new_boolean(finished > 0 && strtoll(fields[1], NULL, 10) > finished));
        json_object_array_add(rows, row);
    }
    free(text);
    return rows;
}

static json_object *file_rows(const char *repo, const char *range)
{
    char *args[] = {"diff", "--no-color", "--no-ext-diff", "--numstat", (char *)range, NULL};
    char *text = git_text(repo, args, 64U * 1024U), *line, *save = NULL;
    json_object *rows = json_object_new_array();
    for (line = text ? strtok_r(text, "\n", &save) : NULL; line && rr_length(rows) < RR_FILES;
         line = strtok_r(NULL, "\n", &save)) {
        char *first = strchr(line, '\t'), *second = first ? strchr(first + 1, '\t') : NULL;
        json_object *row;
        if (!second)
            continue;
        *first = 0;
        *second = 0;
        row = json_object_new_object();
        f_string_add(row, "path", second + 1);
        f_string_add(row, "added", line);
        f_string_add(row, "deleted", first + 1);
        json_object_array_add(rows, row);
    }
    free(text);
    return rows;
}

/* The rows above are bounded; these totals cover the whole range. */
static void change_totals(json_object *out, const char *repo, const char *range)
{
    char *count_args[] = {"rev-list", "--count", (char *)range, NULL};
    char *stat_args[] = {"diff", "--no-ext-diff", "--shortstat", (char *)range, NULL};
    char *commits = git_text(repo, count_args, 64), *stat = git_text(repo, stat_args, 256), *part, *save = NULL;
    long long files = 0, added = 0, deleted = 0;
    for (part = stat ? strtok_r(stat, ",", &save) : NULL; part; part = strtok_r(NULL, ",", &save)) {
        long long value = strtoll(part, NULL, 10);
        if (strstr(part, " file")) files = value;
        else if (strstr(part, " insertion")) added = value;
        else if (strstr(part, " deletion")) deleted = value;
    }
    if (commits) f_int_add(out, "commit_count", strtoll(commits, NULL, 10));
    if (stat) {
        f_int_add(out, "file_count", files);
        f_int_add(out, "lines_added", added);
        f_int_add(out, "lines_deleted", deleted);
    }
    free(commits);
    free(stat);
}

static void diff_text(json_object *out, const char *repo, const char *range)
{
    char *args[] = {"diff", "--no-color", "--no-ext-diff", (char *)range, NULL};
    char *text = git_text(repo, args, RR_DIFF + 1U), *cursor = text;
    size_t lines = 0;
    bool truncated = text && strlen(text) > RR_DIFF;
    if (!text)
        return;
    while (cursor && (cursor = strchr(cursor, '\n')) && ++lines < RR_DIFF_LINES)
        cursor++;
    if (cursor && lines >= RR_DIFF_LINES) {
        cursor[1] = 0;
        truncated = true;
    }
    if (strlen(text) > RR_DIFF)
        text[RR_DIFF] = 0;
    f_string_add(out, "diff", text);
    json_object_object_add(out, "diff_truncated", json_object_new_boolean(truncated));
    free(text);
}

#define REVIEW_UNCOMMITTED_PATHS 10

/* Uncommitted changes and untracked files in the worker's worktree are not on
 * its branch, so landing the branch would leave them behind. The first
 * porcelain lines name them; the count covers all of them. */
static void uncommitted_paths(json_object *out, const char *worktree, char *text)
{
    json_object *paths = json_object_new_array();
    int count = 0;
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        if (count++ < REVIEW_UNCOMMITTED_PATHS)
            json_object_array_add(paths, json_object_new_string(line));
    }
    f_string_add(out, "worktree", worktree);
    json_object_object_add(out, "uncommitted_paths", paths);
    json_object_object_add(out, "uncommitted_count", json_object_new_int(count));
}

static void worktree_state(json_object *out, const char *head)
{
    char *worktree = review_scalar(head, "worktree"), *text = NULL;
    char *args[] = {"status", "--porcelain", "--untracked-files=normal", NULL};
    struct stat st;
    if (worktree && !lstat(worktree, &st) && S_ISDIR(st.st_mode))
        text = git_text(worktree, args, 64U * 1024U);
    json_object_object_add(out, "uncommitted_changes", text ? json_object_new_boolean(*text != 0) : NULL);
    if (text && *text)
        uncommitted_paths(out, worktree, text);
    free(text);
    free(worktree);
}

const char *review_changes_branch(const struct rr *r)
{
    json_object *items = f_field(r->plan, "deliverables");
    json_object *first = rr_length(items) ? json_object_array_get_idx(items, 0) : NULL;
    json_object *step = plan_find(f_field(r->plan, "steps"), f_string(first, "step"));
    return f_string(f_field(step, "args"), "head");
}

static long long step_finished(const struct rr *r)
{
    json_object *items = f_field(r->plan, "deliverables");
    json_object *first = rr_length(items) ? json_object_array_get_idx(items, 0) : NULL;
    char attempt[F_PATH];
    long long at = 0;
    if (review_attempt_dir(r, f_string(first, "step"), attempt) && !review_epoch_at(attempt, "completed-at", &at))
        at = 0;
    return at;
}

/* The commit the run's agent step left on the worker head: the diff shows that
 * commit, which is what the checks ran on and what landing merges, and says
 * when the branch has moved on since. */
static void bind_verified(const struct rr *r, json_object *out, const char *branch, const char *base, const char *tip,
                          char *range, size_t size)
{
    char commit[65];
    int bound = plan_head_commit(r->run, r->plan, branch, commit);
    if (bound == -2)
        json_object_object_add(out, "checks_on_commit", json_object_new_boolean(false));
    if (bound == -3)
        json_object_object_add(out, "unchecked_commit", json_object_new_boolean(true));
    if (bound || snprintf(range, size, "%s..%s", base, commit) >= (int)size)
        return;
    f_string_add(out, "verified_commit", commit);
    json_object_object_add(out, "tip_moved", json_object_new_boolean(strcmp(tip, commit) != 0));
}

json_object *review_changes(const struct rr *r)
{
    json_object *out = json_object_new_object();
    const char *branch = review_changes_branch(r);
    char head[F_PATH], range[256], ref[160], *base = NULL, *tip = NULL;
    char *args[] = {"rev-parse", "--verify", "--quiet", ref, NULL};
    review_copy_text_field(out, "branch", branch);
    if (!branch || !plan_id(branch) || !head_for_branch(r->project, branch, head) || !r->repo[0]) {
        f_string_add(out, "state", "unavailable: the worker head is no longer recorded");
        return out;
    }
    base = review_scalar(head, "base-ref");
    if (snprintf(ref, sizeof(ref), "refs/heads/%s^{commit}", branch) >= (int)sizeof(ref) ||
        !(task_hex(base, 40) || task_hex(base, 64)) || !(tip = git_text(r->repo, args, 128)) ||
        snprintf(range, sizeof(range), "%s..refs/heads/%s", base, branch) >= (int)sizeof(range)) {
        f_string_add(out, "state", "unavailable: the worker branch or its base commit is missing");
        free(base);
        free(tip);
        return out;
    }
    tip[strcspn(tip, "\r\n")] = 0;
    f_string_add(out, "state", "observed");
    f_string_add(out, "base", base);
    f_string_add(out, "tip", tip);
    bind_verified(r, out, branch, base, tip, range, sizeof(range));
    json_object_object_add(out, "commits", commit_rows(r->repo, range, step_finished(r)));
    json_object_object_add(out, "files", file_rows(r->repo, range));
    change_totals(out, r->repo, range);
    diff_text(out, r->repo, range);
    worktree_state(out, head);
    free(base);
    free(tip);
    return out;
}
