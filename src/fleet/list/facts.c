#include "fleet/list/list.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/parallel.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>

/* What Git and GitHub say about the heads. Every head is asked about in a
 * process of its own (f_parallel), so many heads take as long as the slowest. */
#define ASK_SECONDS 30U
#define FACT_LIMIT 65536U

static bool asked_for(const char *value) { return strcmp(value, "-") != 0; }

/* The states of pull requests are saved for HYDRA_PR_CACHE_TTL seconds, one
 * "NUMBER STATE TIME" a line, in a file for each project: every repository
 * counts its pull requests from 1. */
struct saved_pulls { char path[F_PATH]; char *text; long long oldest; };
static void saved_load(struct saved_pulls *saved, const char *project) {
    const char *ttl = getenv("HYDRA_PR_CACHE_TTL");
    saved->oldest = (long long)time(NULL) - (ttl && *ttl ? strtoll(ttl, NULL, 10) : 300);
    saved->text = NULL;
    if (!f_format(saved->path, sizeof(saved->path), "%s/cache/pr-status/%s", f_home, project)) saved->text = f_read(saved->path, F_LIMIT);
}
/* The saved state of a pull request, to free; NULL when there is none or, for
 * fresh, when it is too old. */
static char *saved_state(const struct saved_pulls *saved, const char *number, bool fresh) {
    size_t length = strlen(number);
    for (const char *line = saved->text; line && *line; line = (line = strchr(line, '\n')) ? line + 1 : NULL) {
        size_t word; const char *state = line + length + 1;
        if (strncmp(line, number, length) || line[length] != ' ' || !(word = strcspn(state, " \n"))) continue;
        if (fresh && strtoll(state + word, NULL, 10) <= saved->oldest) return NULL;
        return strndup(state, word);
    }
    return NULL;
}
static void keep_other_lines(struct hydra_text *text, char *saved, json_object *fetched) {
    char *rest = NULL;
    for (char *line = saved ? strtok_r(saved, "\n", &rest) : NULL; line; line = strtok_r(NULL, "\n", &rest)) {
        size_t length = strcspn(line, " "); char number[32];
        if (length >= sizeof(number)) continue;
        memcpy(number, line, length); number[length] = '\0';
        if (!f_field(fetched, number)) hydra_text_format(text, "%s\n", line);
    }
}
/* A list that cannot save the states still shows them, so this says nothing. */
static void saved_store(struct saved_pulls *saved, json_object *fetched) {
    struct hydra_text text = {0}; char *all, *slash = strrchr(saved->path, '/');
    keep_other_lines(&text, saved->text, fetched);
    json_object_object_foreach(fetched, number, state)
        hydra_text_format(&text, "%s %s %lld\n", number, json_object_get_string(state), (long long)time(NULL));
    if (!slash || !(all = hydra_text_take(&text))) { hydra_text_free(&text); return; }
    *slash = '\0';
    if (!f_mkdirs(saved->path)) { *slash = '/'; (void)f_write(saved->path, all, strlen(all), true); }
    free(all);
}

/* The number of lines a command prints. */
static long long count_lines(char *const argv[]) {
    struct f_capture cap = {0}; long long lines = 0;
    if (!f_run(argv, NULL, 0, ASK_SECONDS, &cap) && !cap.status)
        for (const char *at = cap.out; at && (at = strchr(at, '\n')); at++) lines++;
    f_capture_free(&cap);
    return lines;
}
static json_object *git_facts(const struct f_head *head) {
    char *worktree = f_head_field(head, "worktree"), *base = f_head_field(head, "base-ref"), *counts, *end = NULL; struct hydra_text range = {0}; char *between;
    json_object *git = NULL; long long behind = 0, ahead = 0;
    if (worktree && base && *worktree && *base && f_present(worktree) == F_FOUND) {
        hydra_text_format(&range, "%s...HEAD", base);
        if ((between = hydra_text_take(&range))) {
            char *compare[] = {(char *)"git", (char *)"-C", worktree, (char *)"rev-list", (char *)"--left-right", (char *)"--count", between, NULL};
            char *changes[] = {(char *)"git", (char *)"-C", worktree, (char *)"status", (char *)"--porcelain=v1", NULL};
            if ((counts = f_answer_line(compare))) { behind = strtoll(counts, &end, 10); ahead = strtoll(end, NULL, 10); }
            free(counts); free(between);
            git = json_object_new_object();
            f_string_add(git, "base_ref", base); f_int_add(git, "ahead", ahead); f_int_add(git, "behind", behind); f_int_add(git, "dirty", count_lines(changes));
        }
    }
    free(worktree); free(base);
    return git;
}
static char *pull_state(char *number) {
    char *view[] = {(char *)"gh", (char *)"pr", (char *)"view", number, (char *)"--json", (char *)"state,isDraft",
        (char *)"--jq", (char *)"if .isDraft and .state == \"OPEN\" then \"DRAFT\" else .state end", NULL};
    struct f_capture cap = {0}; char *state = NULL;
    if (strspn(number, "0123456789") == strlen(number) && !f_run(view, NULL, 0, ASK_SECONDS, &cap) && !cap.status && cap.out) {
        size_t length = strspn(cap.out, "ABCDEFGHIJKLMNOPQRSTUVWXYZ_");
        if (length && (!cap.out[length] || cap.out[length] == '\n')) state = strndup(cap.out, length);
    }
    f_capture_free(&cap);
    return state;
}

struct asking { struct list_heads *list; struct list_wants wants; };
/* A pull request whose saved state is good has pull_state set already. */
static bool needs_pull(const struct asking *asking, const struct list_row *row) { return asking->wants.pulls && asked_for(row->pull) && !row->pull_state; }
static json_object *ask(void *context, size_t item) {
    struct asking *asking = context; struct list_row *row = &asking->list->rows[item];
    const struct f_head *head = f_heads_find(&asking->list->heads, row->branch); json_object *facts = json_object_new_object(); char *state;
    if (asking->wants.git && head && *row->state.instance) json_object_object_add(facts, "git", git_facts(head));
    if (needs_pull(asking, row) && (state = pull_state(row->pull))) { f_string_add(facts, "pull", state); free(state); }
    return facts;
}
static bool nothing_to_ask(const struct asking *asking) {
    for (size_t i = 0; i < asking->list->count; i++) if (needs_pull(asking, &asking->list->rows[i])) return false;
    return !asking->wants.git;
}
static void take_git(struct list_row *row, json_object *git) {
    const char *base = f_string(git, "base_ref");
    if (!base || !(row->base_ref = strdup(base))) return;
    row->ahead = json_object_get_int64(f_field(git, "ahead")); row->behind = json_object_get_int64(f_field(git, "behind"));
    row->dirty = json_object_get_int64(f_field(git, "dirty"));
}
static void use_saved(struct list_heads *list, const struct saved_pulls *saved) {
    for (size_t i = 0; i < list->count; i++)
        if (asked_for(list->rows[i].pull)) list->rows[i].pull_state = saved_state(saved, list->rows[i].pull, true);
}
/* Without an answer from GitHub, what it last said is better than nothing. */
static void take_pull(struct list_row *row, const char *state, const struct saved_pulls *saved, json_object *fetched) {
    if (state) f_string_add(fetched, row->pull, state);
    row->pull_state = state ? strdup(state) : saved_state(saved, row->pull, false);
    if (!row->pull_state) row->pull_state = strdup("UNKNOWN");
}
void list_facts(struct list_heads *list, struct list_wants wants) {
    struct asking asking = {list, wants}; struct saved_pulls saved = {.text = NULL}; json_object *facts, *fetched = json_object_new_object();
    if (wants.pulls) saved_load(&saved, list->heads.project);
    if (wants.pulls && !wants.refresh) use_saved(list, &saved);
    facts = nothing_to_ask(&asking) ? NULL : f_parallel(list->count, F_PARALLEL, FACT_LIMIT, ask, &asking);
    for (size_t i = 0; i < list->count; i++) {
        struct list_row *row = &list->rows[i]; json_object *fact = facts ? json_object_array_get_idx(facts, i) : NULL;
        take_git(row, f_field(fact, "git"));
        if (needs_pull(&asking, row)) take_pull(row, f_string(fact, "pull"), &saved, fetched);
    }
    if (json_object_object_length(fetched)) saved_store(&saved, fetched);
    json_object_put(facts); json_object_put(fetched); free(saved.text);
}
