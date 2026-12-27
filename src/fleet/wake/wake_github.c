#include "fleet/wake/wake.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* The built-in source: open pull requests and issues of the repository, read
 * with gh. A pull request is a new event for each commit it gets, an issue
 * once. Whose count is up to the user. For anything else on GitHub a check
 * command is a few lines (docs/wakes.md), so this one stays small. */
#define PAGE 100
#define PAGES 10
bool wake_github_kind(const char *kind) {
    static const char *const kinds[] = {"pull-requests", "issues", "all", NULL};
    return f_listed(kinds, kind);
}
static json_object *ask(const char *path, struct wake_error *error) {
    /* What is used below; a full answer holds the repository with each item. */
    static const char used[] = "[.[] | {number, title, html_url, draft, author_association, pull_request, body: (.body // \"\" | .[0:16384]), "
        "user: (.user | {login, type}), head: (.head | {ref, sha, repo: (.repo | {full_name})}), base: (.base | {repo: (.repo | {full_name})})}]";
    char *argv[] = {(char *)"gh", (char *)"api", (char *)path, (char *)"--jq", (char *)used, NULL};
    struct f_capture cap = {0};
    json_object *answer = NULL;
    if (!f_run(argv, NULL, 0, 30, &cap) && !cap.status && cap.out) answer = f_parse_value(cap.out);
    if (!json_object_is_type(answer, json_type_array)) {
        char message[400];
        json_object_put(answer);
        answer = NULL;
        if (cap.err) cap.err[strcspn(cap.err, "\n")] = '\0';
        (void)hydra_text_show(message, sizeof(message), cap.err && *cap.err ? cap.err : "gh gave no answer");
        (void)wake_fail(error, "github_failed", message, "check that gh is installed and signed in: gh auth status");
    }
    f_capture_free(&cap);
    return answer;
}
/* All of them, not only the newest: one that is missed when the wake is added
 * would look new once others are closed. */
static json_object *ask_all(const char *path, struct wake_error *error) {
    json_object *all = json_object_new_array();
    size_t i, count = PAGE;
    int page;
    for (page = 1; page <= PAGES && count == PAGE; page++) {
        char address[200];
        json_object *items = f_format(address, sizeof(address), "%s&per_page=%d&page=%d", path, PAGE, page) ? NULL : ask(address, error);
        if (!items) { json_object_put(all); return NULL; }
        count = json_object_array_length(items);
        for (i = 0; i < count; i++) json_object_array_add(all, json_object_get(json_object_array_get_idx(items, i)));
        json_object_put(items);
    }
    return all;
}
static bool from_member(json_object *item) {
    static const char *const members[] = {"OWNER", "MEMBER", "COLLABORATOR", NULL};
    const char *relation = f_string(item, "author_association"), *type = f_string(f_field(item, "user"), "type");
    return relation && f_listed(members, relation) && (!type || strcmp(type, "Bot"));
}
/* "eve (contributor)": the login and what GitHub says they are to the repository. */
static void add_author(json_object *input, json_object *item) {
    const char *login = f_string(f_field(item, "user"), "login"), *relation = f_string(item, "author_association");
    char text[200], role[40];
    size_t i;
    (void)hydra_text_show(role, sizeof(role), relation && strcmp(relation, "NONE") ? relation : "outsider");
    for (i = 0; role[i]; i++) role[i] = (char)(role[i] == '_' ? ' ' : tolower((unsigned char)role[i]));
    if (!f_format(text, sizeof(text), "%s (%s)", login ? login : "a deleted user", role)) f_string_add(input, "author", text);
}
/* what: "Pull request" or "Issue"; sha: of the last commit, or NULL. */
static void add(json_object *events, json_object *item, const char *what, const char *sha, json_object *problems) {
    const char *title = f_string(item, "title"), *body = f_string(item, "body"), *reason;
    int number = json_object_get_int(f_field(item, "number"));
    struct hydra_text text = {0};
    json_object *input = json_object_new_object(), *event;
    char about[40], id[120], *full;
    const char *kind = sha ? "pr" : "issue";
    hydra_text_format(&text, "%s #%d: %s", what, number, title ? title : "");
    full = hydra_text_take(&text);
    if (full && number > 0 && !f_format(about, sizeof(about), "%s-%d", kind, number) &&
        !f_format(id, sizeof(id), "%s%s%.64s", about, sha ? "@" : "", sha ? sha : "")) {
        f_string_add(input, "id", id); f_string_add(input, "about", about); f_string_add(input, "title", full);
        f_nullable_add(input, "url", f_string(item, "html_url")); f_nullable_add(input, "text", body);
        f_string_add(input, "kind", sha ? "pull request" : "issue");
        add_author(input, item);
        event = wake_event(input, &reason);
        if (event) json_object_array_add(events, event);
        else json_object_array_add(problems, json_object_new_string(reason));
    }
    free(full);
    json_object_put(input);
}
static bool head_branch(json_object *heads, const char *branch) {
    size_t i, count = json_object_array_length(heads);
    for (i = 0; i < count; i++) {
        const char *head = f_string(json_object_array_get_idx(heads, i), "branch");
        if (head && !strcmp(head, branch)) return true;
    }
    return false;
}
static bool on_branch(const char *sha, const char *branch) {
    char *argv[] = {(char *)"git", (char *)"merge-base", (char *)"--is-ancestor", (char *)sha, (char *)branch, NULL};
    struct f_capture cap = {0};
    bool found = !f_run(argv, NULL, 0, 10, &cap) && !cap.status;
    f_capture_free(&cap);
    return found;
}
/* Hydra's own work: the branch of a head, in this repository or, when the user
 * pushes to a fork, with a commit of that head. The name alone is not enough,
 * anyone can choose the same one in a fork. */
static bool own(json_object *pull, json_object *heads) {
    json_object *head = f_field(pull, "head");
    const char *branch = f_string(head, "ref"), *sha = f_string(head, "sha");
    if (!branch || !sha || *sha == '-' || !head_branch(heads, branch)) return false;
    return f_equal(f_field(head, "repo"), "full_name", f_field(f_field(pull, "base"), "repo"), "full_name") || on_branch(sha, branch);
}
static int pulls(json_object *events, bool everyone, json_object *heads, json_object *problems, struct wake_error *error) {
    json_object *all = ask_all("repos/{owner}/{repo}/pulls?state=open&sort=updated&direction=desc", error);
    size_t i, count = all ? json_object_array_length(all) : 0;
    for (i = 0; i < count; i++) {
        json_object *pull = json_object_array_get_idx(all, i);
        const char *sha = f_string(f_field(pull, "head"), "sha");
        if (sha && (everyone || from_member(pull)) && !json_object_get_boolean(f_field(pull, "draft")) && !own(pull, heads)) add(events, pull, "Pull request", sha, problems);
    }
    json_object_put(all);
    return all ? 0 : -1;
}
static int issues(json_object *events, bool everyone, json_object *problems, struct wake_error *error) {
    json_object *all = ask_all("repos/{owner}/{repo}/issues?state=open&sort=created&direction=desc", error);
    size_t i, count = all ? json_object_array_length(all) : 0;
    for (i = 0; i < count; i++) {
        json_object *issue = json_object_array_get_idx(all, i);
        if (!f_field(issue, "pull_request") && (everyone || from_member(issue))) add(events, issue, "Issue", NULL, problems);
    }
    json_object_put(all);
    return all ? 0 : -1;
}
json_object *wake_github(const char *kind, bool everyone, json_object *heads, json_object *problems, struct wake_error *error) {
    json_object *events = json_object_new_array();
    if ((strcmp(kind, "issues") && pulls(events, everyone, heads, problems, error)) || (strcmp(kind, "pull-requests") && issues(events, everyone, problems, error))) {
        json_object_put(events);
        return NULL;
    }
    return events;
}
