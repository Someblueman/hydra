#define _XOPEN_SOURCE 700
#include "fleet/head/spawn.h"
#include "fleet/agent/agent.h"
#include "fleet/head/head.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/process.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define GITHUB_SECONDS 120

/* --- asking gh --- */

/* What it prints, to free, or NULL; then *complaint, unless that is NULL, is
 * what it said. */
static char *gh(const char *const args[], char **complaint) {
    char *argv[16] = {(char *)"gh"}; size_t count = 1; struct f_capture cap = {0}; char *out = NULL;
    while (*args && count + 1 < sizeof(argv) / sizeof(*argv)) argv[count++] = (char *)*args++;
    if (!f_run(argv, NULL, 0, GITHUB_SECONDS, &cap) && !cap.status) { out = cap.out; cap.out = NULL; }
    else if (complaint) { *complaint = cap.err && *cap.err ? cap.err : cap.out; if (*complaint == cap.err) cap.err = NULL; else cap.out = NULL; }
    f_capture_free(&cap);
    return out;
}
static bool gh_ready(void) {
    char *path = agent_executable("gh", false), *said = path ? gh((const char *const[]){"auth", "status", NULL}, NULL) : NULL; bool there = path, ready = said;
    free(path); free(said);
    if (!there) fputs("Error: GitHub CLI (gh) is not installed\nInstall it from: https://cli.github.com/\n", stderr);
    else if (!ready) fputs("Error: GitHub CLI is not authenticated\nRun: gh auth login\n", stderr);
    return ready;
}
static bool number_valid(const char *what, const char *number) {
    const char *wrong = !*number ? "is required" : number[strspn(number, "0123456789")] ? "must be a positive integer" : !strcmp(number, "0") ? "must be greater than 0" : NULL;
    if (wrong) fprintf(stderr, "Error: %s number %s\n", what, wrong);
    return !wrong;
}
/* Cuts the first line off text. */
static char *next_line(char **text) {
    char *line = *text, *end = line + strcspn(line, "\n");
    *text = *end ? end + 1 : end;
    *end = '\0';
    return line;
}

/* --- issues --- */

/* What a character of the title becomes in a branch name; "\0" for nothing. */
static char branch_letter(char letter) {
    unsigned char byte = (unsigned char)letter;
    if (byte < 128 && isalnum(byte)) return (char)tolower(byte);
    return byte == ' ' || byte == '-' ? '-' : '\0';
}
/* "Fix: the Button (again)" is fix-the-button-again, 50 characters at most. */
static void title_words(const char *title, char out[51]) {
    size_t used = 0;
    for (; *title && used < 50; title++) {
        char add = branch_letter(*title); bool again = add == '-' && (!used || out[used - 1] == '-');
        if (add && !again) out[used++] = add;
    }
    while (used && out[used - 1] == '-') used--;
    out[used] = '\0';
}
char *github_issue_branch(const char *number) {
    char *text, *rest, *state, *title, words[51]; struct hydra_text branch = {0};
    if (!gh_ready() || !number_valid("Issue", number)) return NULL;
    fprintf(stderr, "Fetching issue #%s from GitHub...\n", number);
    if (!(text = rest = gh((const char *const[]){"issue", "view", number, "--json", "title,state", "--jq", ".state, .title", NULL}, NULL))) {
        fprintf(stderr, "Error: Failed to fetch issue #%s\nMake sure you're in a GitHub repository and the issue exists\n", number);
        return NULL;
    }
    state = next_line(&rest); title = next_line(&rest);
    if (!*title) { fputs("Error: Could not parse issue title\n", stderr); free(text); return NULL; }
    if (!strcmp(state, "CLOSED")) {
        fprintf(stderr, "Warning: Issue #%s is closed\n", number);
        if (!confirmed("Continue anyway?")) { fputs("Aborted\n", stderr); free(text); return NULL; }
    }
    title_words(title, words);
    hydra_text_format(&branch, *words ? "issue-%s-%s" : "issue-%s%s", number, words);
    free(text);
    if ((text = hydra_text_take(&branch))) fprintf(stderr, "Generated branch name: %s\n", text);
    return text;
}
char *github_issue_body(const char *number) {
    char *body;
    if (!number_valid("Issue", number) || !gh_ready()) return NULL;
    if (!(body = gh((const char *const[]){"issue", "view", number, "--json", "body", "--jq", ".body", NULL}, NULL))) fprintf(stderr, "Error: Failed to fetch issue #%s body\n", number);
    return body;
}

/* --- the commits of a pull request --- */

static bool ancestor(const char *older, const char *newer) { const char *const args[] = {"merge-base", "--is-ancestor", older, newer, NULL}; return !git_run(NULL, -1, args); }
static bool full_ref(const char *branch, char ref[F_PATH]) { return !f_format(ref, F_PATH, "refs/heads/%s", branch); }

/* The commit that a remote has under this name; "" when it has none. */
static void fetch(const char *remote, const char *source, char commit[72]) {
    char ref[64], from_to[F_PATH], peeled[80], *found = NULL; const char *const get[] = {"fetch", "-q", "--no-tags", remote, from_to, NULL}, *const read[] = {"rev-parse", "--verify", "-q", peeled, NULL}, *const drop[] = {"update-ref", "-d", ref, NULL};
    *commit = '\0';
    if (f_format(ref, sizeof(ref), "refs/hydra/pull-%ld", (long)getpid()) || f_format(from_to, sizeof(from_to), "+%s:%s", source, ref) || f_format(peeled, sizeof(peeled), "%s^{commit}", ref) || git_run(NULL, -1, get)) return;
    if ((found = git_answer(NULL, read)) && f_copy(commit, 72, found)) *commit = '\0';
    free(found);
    (void)git_run(NULL, -1, drop);
}
static void add_remotes(struct words *remotes) {
    static const char *const list[] = {"remote", NULL}; struct git git; char *line = NULL; size_t size = 0; ssize_t length;
    words_add(remotes, "origin", 6);
    if (!git_open(&git, NULL, -1, list)) return;
    while ((length = getline(&line, &size, git.out)) > 0) {
        if (line[length - 1] == '\n') line[--length] = '\0';
        if (strcmp(line, "origin")) words_add(remotes, line, (size_t)length);
    }
    free(line);
    (void)git_close(&git);
}
struct pull { const char *number, *branch, *expected; bool fork; char commit[72], remote[256]; };
/* It has to be the commit that GitHub named: with a fork as origin, origin has
 * other requests under the same numbers. */
static bool fetch_pull(struct pull *pull) {
    struct words remotes = {0}; char sources[2][F_PATH]; bool found = false;
    if (f_format(sources[0], sizeof(sources[0]), "refs/pull/%s/head", pull->number) || !full_ref(pull->branch, sources[1])) return false;
    add_remotes(&remotes);
    for (size_t i = 0; !found && i < remotes.count * 2; i++) {
        fetch(remotes.at[i / 2], sources[i % 2], pull->commit);
        found = *pull->commit && (!*pull->expected || !strcmp(pull->commit, pull->expected)) && !f_copy(pull->remote, sizeof(pull->remote), remotes.at[i / 2]);
    }
    words_free(&remotes);
    if (!found) fprintf(stderr, "Error: could not fetch the commits of PR #%s from any remote\nNext: check 'git remote -v' and 'git fetch', then try again\n", pull->number);
    return found;
}
/* Makes the local branch, or moves one that is only behind. Local work is never
 * moved. */
static bool put_on_branch(const struct pull *pull, const char *branch) {
    char ref[F_PATH], move[F_PATH + 80]; const char *const make[] = {"branch", "--no-track", "--", branch, pull->commit, NULL}, *const forward[] = {"fetch", "-q", ".", move, NULL};
    if (!full_ref(branch, ref)) return false;
    if (!branch_there(branch, true)) return !git_run(NULL, STDERR_FILENO, make);
    if (ancestor(pull->commit, ref)) return true;
    if (!ancestor(ref, pull->commit)) {
        fprintf(stderr, "Error: local branch '%s' has other commits than PR #%s\nNext: rename or merge your branch '%s', then run hydra spawn --pr %s again\n", branch, pull->number, branch, pull->number);
        return false;
    }
    if (!f_format(move, sizeof(move), "%s:%s", pull->commit, ref) && !git_run(NULL, STDERR_FILENO, forward)) return true;
    fprintf(stderr, "Error: local branch '%s' is behind PR #%s and could not be moved\n", branch, pull->number);
    return false;
}
static char *place_pull(struct pull *pull) {
    char ref[F_PATH], upstream[F_PATH]; struct hydra_text name = {0}; char *branch;
    if (!fetch_pull(pull) || !full_ref(pull->branch, ref)) return NULL;
    /* The branch of a fork can have the name of one with other work here. */
    if (pull->fork && branch_there(pull->branch, true) && !ancestor(pull->commit, ref)) hydra_text_format(&name, "pr-%s-", pull->number);
    hydra_text_add(&name, pull->branch);
    if (!(branch = hydra_text_take(&name))) return NULL;
    if (!put_on_branch(pull, branch)) { free(branch); return NULL; }
    if (!pull->fork && !f_format(upstream, sizeof(upstream), "--set-upstream-to=%s/%s", pull->remote, branch)) (void)git_run(NULL, -1, (const char *const[]){"branch", "-q", upstream, branch, NULL});
    return branch;
}
char *github_pull_branch(const char *number, bool look) {
    char *text, *rest, *branch = NULL; struct pull pull = {.number = number};
    if (!gh_ready() || !number_valid("PR", number)) return NULL;
    fprintf(stderr, "Fetching PR #%s from GitHub...\n", number);
    text = rest = gh((const char *const[]){"pr", "view", number, "--json", "headRefName,headRefOid,isCrossRepository", "--jq", ".headRefName, .headRefOid, .isCrossRepository", NULL}, NULL);
    if (text) { pull.branch = next_line(&rest); pull.expected = next_line(&rest); pull.fork = !strcmp(next_line(&rest), "true"); }
    if (!text || !*pull.branch || !branch_valid(pull.branch)) fprintf(stderr, "Error: Failed to fetch PR #%s\n", number);
    else {
        fprintf(stderr, "PR branch: %s\n", pull.branch);
        branch = look ? strdup(pull.branch) : place_pull(&pull);
    }
    free(text);
    return branch;
}

/* --- a new pull request --- */

/* It holds what is on origin: push unless that has every local commit. */
static bool pushed(const char *branch) {
    char ref[F_PATH]; const char *const own[] = {"rev-parse", "--verify", "-q", ref, NULL}, *const theirs[] = {"ls-remote", "origin", ref, NULL}, *const push[] = {"push", "-u", "origin", branch, NULL};
    char *local, *remote; bool there;
    if (!full_ref(branch, ref)) return false;
    local = git_answer(NULL, own); remote = git_answer(NULL, theirs);
    if (remote) remote[strcspn(remote, "\t")] = '\0';
    there = local && remote && *remote && (!strcmp(local, remote) || ancestor(local, remote));
    free(local); free(remote);
    if (there) return true;
    fputs("Pushing branch to origin...\n", stderr);
    if (!git_run(NULL, STDERR_FILENO, push)) return true;
    fputs("Error: Failed to push branch to origin\n", stderr);
    return false;
}
char *github_pull_create(const char *branch, bool draft) {
    char *said = NULL, *out, *number = NULL; const char *at;
    if (!*branch) { fputs("Error: Branch is required\n", stderr); return NULL; }
    if (!gh_ready() || !pushed(branch)) return NULL;
    if (!(out = gh((const char *const[]){"pr", "create", "--head", branch, "--fill", draft ? "--draft" : NULL, NULL}, &said))) {
        fprintf(stderr, "Error: Failed to create PR: %s\n", said ? said : "");
        free(said);
        return NULL;
    }
    if ((at = strstr(out, "/pull/")) && isdigit((unsigned char)at[6])) number = strndup(at + 6, strspn(at + 6, "0123456789"));
    else fputs("Error: Could not extract PR number from response\n", stderr);
    free(out);
    return number;
}
int pull_create_command(int argc, char **argv) {
    char *number = argc >= 1 && argc <= 2 ? github_pull_create(argv[0], argc == 2 && !strcmp(argv[1], "--draft")) : NULL;
    if (number) puts(number);
    free(number);
    return number ? 0 : 1;
}
