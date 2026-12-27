#include "fleet/wake/wake.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>

/* The built-in source: open pull requests and issues of the repository, read
 * with gh. A pull request is a new event for each commit it gets, an issue
 * once. Comments are not: an agent that comments would wake the next one. */
bool wake_github_kind(const char *kind) {
    static const char *const kinds[] = {"pull-requests", "issues", "all", NULL};
    return f_listed(kinds, kind);
}
static json_object *ask(const char *path, struct wake_error *error) {
    char *argv[] = {(char *)"gh", (char *)"api", (char *)path, NULL};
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
static bool from_member(json_object *item) {
    static const char *const members[] = {"OWNER", "MEMBER", "COLLABORATOR", NULL};
    const char *relation = f_string(item, "author_association"), *type = f_string(f_field(item, "user"), "type");
    return relation && f_listed(members, relation) && (!type || strcmp(type, "Bot"));
}
/* what: "Pull request" or "Issue"; sha: of the last commit, or NULL. */
static void add(json_object *events, json_object *item, const char *what, const char *sha, json_object *problems) {
    const char *title = f_string(item, "title"), *body = f_string(item, "body"), *login = f_string(f_field(item, "user"), "login"), *reason;
    int number = json_object_get_int(f_field(item, "number"));
    struct hydra_text text = {0};
    json_object *input = json_object_new_object(), *event;
    char about[40], id[120], *full;
    const char *kind = sha ? "pr" : "issue";
    hydra_text_format(&text, "%s #%d by %s: %s", what, number, login ? login : "a deleted user", title ? title : "");
    full = hydra_text_take(&text);
    if (full && number > 0 && !f_format(about, sizeof(about), "%s-%d", kind, number) &&
        !f_format(id, sizeof(id), "%s%s%.64s", about, sha ? "@" : "", sha ? sha : "")) {
        f_string_add(input, "id", id); f_string_add(input, "about", about); f_string_add(input, "title", full);
        f_nullable_add(input, "url", f_string(item, "html_url")); f_nullable_add(input, "text", body);
        f_string_add(input, "from", from_member(item) ? "member" : "outsider");
        event = wake_event(input, &reason);
        if (event) json_object_array_add(events, event);
        else json_object_array_add(problems, json_object_new_string(reason));
    }
    free(full);
    json_object_put(input);
}
/* The branch of a Hydra head: its pull request is Hydra's own work. */
static bool own(json_object *pull, json_object *heads) {
    const char *branch = f_string(f_field(pull, "head"), "ref");
    size_t i, count = json_object_array_length(heads);
    for (i = 0; branch && i < count; i++) {
        const char *head = f_string(json_object_array_get_idx(heads, i), "branch");
        if (head && !strcmp(head, branch)) return true;
    }
    return false;
}
static int pulls(json_object *events, json_object *heads, json_object *problems, struct wake_error *error) {
    json_object *all = ask("repos/{owner}/{repo}/pulls?state=open&sort=updated&direction=desc&per_page=50", error);
    size_t i, count = all ? json_object_array_length(all) : 0;
    for (i = 0; i < count; i++) {
        json_object *pull = json_object_array_get_idx(all, i);
        const char *sha = f_string(f_field(pull, "head"), "sha");
        if (sha && !json_object_get_boolean(f_field(pull, "draft")) && !own(pull, heads)) add(events, pull, "Pull request", sha, problems);
    }
    json_object_put(all);
    return all ? 0 : -1;
}
static int issues(json_object *events, json_object *problems, struct wake_error *error) {
    json_object *all = ask("repos/{owner}/{repo}/issues?state=open&sort=created&direction=desc&per_page=50", error);
    size_t i, count = all ? json_object_array_length(all) : 0;
    for (i = 0; i < count; i++) {
        json_object *issue = json_object_array_get_idx(all, i);
        if (!f_field(issue, "pull_request")) add(events, issue, "Issue", NULL, problems);
    }
    json_object_put(all);
    return all ? 0 : -1;
}
json_object *wake_github(const char *kind, json_object *heads, json_object *problems, struct wake_error *error) {
    json_object *events = json_object_new_array();
    if ((strcmp(kind, "issues") && pulls(events, heads, problems, error)) || (strcmp(kind, "pull-requests") && issues(events, problems, error))) {
        json_object_put(events);
        return NULL;
    }
    return events;
}
