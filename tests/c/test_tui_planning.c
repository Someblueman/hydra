/* Pure planning helpers of the native TUI: task-name branches, the profile
 * named by the guided local policy, and readable validation failures. */
#include "../../src/tui/task_name.h"
#include "../../src/tui/plan_diagnostics.h"
#include "../../src/tui/plan_summary.h"
#include "../../src/tui/plan_draft.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(int ok, const char *name) {
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) failures++;
}

static void branch_case(const char *name, const char *expected, const char *label) {
    char out[256] = "sentinel";
    int ok = task_branch_name(name, out, sizeof(out));
    if (!expected) {
        check(!ok && !out[0], label);
        return;
    }
    check(ok && !strcmp(out, expected) && task_branch_valid(out), label);
    if (!ok || strcmp(out, expected)) printf("    got \"%s\", expected \"%s\"\n", out, expected);
}

static void branch_cases(void) {
    char long_name[300], out[256];
    branch_case("add kill dry run", "add-kill-dry-run", "spaces become single separators");
    branch_case("add\tkill \t  dry\n run", "add-kill-dry-run", "tabs and whitespace runs collapse");
    branch_case("Add Kill Dry-Run", "add-kill-dry-run", "uppercase letters are lowercased");
    branch_case("fix: kill --dry-run (v2.1)!", "fix-kill-dry-run-v2-1", "punctuation runs collapse to one separator");
    branch_case("  --leading and trailing--  ", "leading-and-trailing", "leading and trailing separators are trimmed");
    branch_case("feat/add kill", "feat/add-kill", "slashes keep branch components");
    branch_case("feat // a..b", "feat/a-b", "slash runs never repeat and dots never survive");
    branch_case("caf\xc3\xa9 r\xc3\xa9sum\xc3\xa9", "caf-r-sum", "UTF-8 bytes are separators, not transliterated");
    branch_case("bad\xff\xfe" "bytes", "bad-bytes", "invalid bytes are separators");
    branch_case("\xe2\x9c\x93 !!! ---", NULL, "a name without letters or digits is refused");
    branch_case("   ", NULL, "whitespace only is refused");
    branch_case("", NULL, "empty input is refused");
    branch_case("feature/add-kill_v2.1", "feature/add-kill_v2.1", "an already valid name is unchanged");
    branch_case("Feature-X", "Feature-X", "valid mixed case is kept as typed");
    branch_case("x.lock", "x-lock", "Git's .lock suffix is rewritten");
    branch_case(".hidden", "hidden", "leading dots are rewritten");
    branch_case("a/.b", "a/b", "components never start with a dot");
    branch_case("-flag", "flag", "a leading dash is rewritten");
    memset(long_name, 'a', sizeof(long_name) - 1U);
    long_name[sizeof(long_name) - 1U] = '\0';
    long_name[10] = ' ';
    check(task_branch_name(long_name, out, sizeof(out)) && strlen(out) == TASK_BRANCH_SLUG_MAX &&
          out[TASK_BRANCH_SLUG_MAX - 1U] != '-', "derived branches are bounded without a trailing separator");
    memset(long_name, 'a', 200U); long_name[200] = '\0';
    check(task_branch_name(long_name, out, sizeof(out)) && strlen(out) == 200U, "long valid names are kept");
    check(task_branch_name("a b c", out, 3U) && !strcmp(out, "a"), "a small output buffer bounds the slug");
    check(!task_branch_name("a b", out, 0U), "a zero-sized output is refused");
    check(!task_branch_valid("a b") && !task_branch_valid("a//b") && !task_branch_valid("a/") &&
          !task_branch_valid("a@{b") && !task_branch_valid("a.") && task_branch_valid("a_b.c/d-e"),
          "validity mirrors Hydra's spawn branch rules");
}

static void profile_cases(void) {
    check(task_profile_tool("codex") && task_profile_tool("claude-code") && task_profile_tool("pi2"),
          "plan IDs name a profile tool");
    check(!task_profile_tool("none") && !task_profile_tool("") && !task_profile_tool("-") && !task_profile_tool(NULL),
          "absent profiles authorize no agent tool");
    check(!task_profile_tool("Bad") && !task_profile_tool("bad name") && !task_profile_tool("trail-") &&
          !task_profile_tool("a--b") && !task_profile_tool("9lives") && !task_profile_tool("a\"b"),
          "profiles outside the plan ID grammar are not named");
}

static void summary_cases(void) {
    static char out[4096];
    const char *dirty =
        "{\"schema_version\":1,\"ok\":false,\"data\":{\"diagnostics\":[{\"path\":\"source\",\"code\":\"invalid_source\","
        "\"message\":\"source \\/repo has 1 tracked change: README; commit\",\"source\":\"\\/repo\",\"condition\":\"tracked_changes\","
        "\"recovery\":\"commit or stash these changes in \\/repo, then validate again\",\"changed_paths\":[\"README\"],\"changed_count\":1},"
        "{\"path\":\"tools\",\"code\":\"unauthorized\",\"message\":\"say \\\"hi\\\"\\u0007\"}],\"coverage\":[]},"
        "\"error\":{\"code\":\"invalid_plan\",\"message\":\"plan compilation failed; see data.diagnostics\"}}";
    size_t n = plan_failure_summary(dirty, out, sizeof(out));
    check(n && strstr(out, "Validation failed; no execution occurred.\n- source: source /repo has 1 tracked change: README; commit\n"
                           "  Next: commit or stash these changes in /repo, then validate again\n- tools: say \"hi\"?") != NULL,
          "diagnostics become readable messages with recovery");
    check(n && !strstr(out, "- plan compilation failed") && strstr(out, "Compiler response:\n{\"schema_version\"") != NULL,
          "the envelope message is not repeated and raw detail follows");
    check(plan_failure_summary("{\"ok\":false,\"error\":{\"message\":\"x\"}}", out, sizeof(out)) == 0 && !out[0],
          "responses without diagnostics are shown unchanged");
    check(plan_failure_summary("{\"data\":{\"diagnostics\":[{\"path\":\"a\",\"message\":\"unterminated", out, sizeof(out)) == 0,
          "truncated responses are shown unchanged");
    check(plan_failure_summary(dirty, out, 8U) == 7U && strlen(out) == 7U, "the summary is bounded by its buffer");
}

static void execution_cases(void) {
    static const char guided[] = "Plan fixture (hydra-plan-1)\nObjective\n\nContext:\nTools: sh , make , profile:codex\n"
        "Effects: execute , worktree\nDeclared repository writes: @spawned:*\n"
        "Budgets: parallelism 1; wall time 3600 seconds; artifacts 1048576 bytes; heads 4; disk floor 1024 MiB; retries 0; repairs 0\n";
    static const char fixture[] = "Tools: sh\nDeclared repository writes:\n"
        "Budgets: parallelism 1; wall time 181 seconds; artifacts 4096 bytes; heads 1; disk floor 1 MiB; retries 0; repairs 0\n";
    struct plan_summary s;
    char out[512];
    check(plan_summary_parse(guided, sizeof(guided) - 1U, &s) && s.parallelism == 1U && s.heads == 4U && s.minutes == 60U,
          "the approval summary reads the guided policy budgets");
    plan_summary_policy(&s, out, sizeof(out));
    check(!strcmp(out, "tools sh, make, profile:codex; parallelism 1; at most 4 heads; 60 min wall time"),
          "the policy summary names tools and budgets");
    plan_summary_consequences(&s, 3U, 1U, out, sizeof(out));
    check(!strcmp(out, "Runs 3 steps, spawns 1 head, up to 60 minutes; writes only inside heads it spawns."),
          "consequences name steps, spawned heads, time and the write boundary");
    check(plan_summary_parse(fixture, sizeof(fixture) - 1U, &s) && s.minutes == 4U && !s.writes[0],
          "partial minutes round up and empty writes stay empty");
    plan_summary_consequences(&s, 1U, 0U, out, sizeof(out));
    check(!strcmp(out, "Runs 1 step, spawns 0 heads, up to 4 minutes; declares no repository writes."),
          "a plan without declared writes says so");
    check(!plan_summary_parse("Tools: sh\n", 10U, &s), "a preview without budgets has no approval summary");
}

/* A draft not validated yet, read in words from the JSON it was published
 * as: the workflow schema (spawn, command and agent steps, the envelope's
 * limits) and the simple form (agent instructions, a command to run). */
static void draft_cases(void) {
    static const char schema[] = "{\"schema_version\":1,\"objective\":\"x\",\"envelope\":{\"tools\":[\"sh\",\"profile:codex\"],"
        "\"writes\":[],\"parallelism\":2,\"timeout_seconds\":181},\"steps\":[{\"id\":\"spawn\",\"role\":\"work\",\"kind\":\"spawn\",\"needs\":[],"
        "\"args\":{\"branch\":\"plan-smoke\"}},{\"id\":\"compose\",\"role\":\"compose\",\"kind\":\"exec\",\"needs\":[\"spawn\"],"
        "\"args\":{\"head\":\"plan-smoke\",\"argv\":[\"sh\",\"compose.sh\"],\"timeout\":30}},{\"id\":\"write\",\"role\":\"work\","
        "\"kind\":\"exec\",\"args\":{\"head\":\"plan-smoke\",\"profile\":\"codex\",\"prompt\":\"Write the report.\",\"result_file\":\"r\"}}]}";
    static const char asks[] = "{\"plan\":\"simple-1\",\"steps\":[{\"id\":\"implement\",\"agent\":\"Create greeting.txt.\"},"
        "{\"id\":\"look\",\"human\":\"Is it right?\"},{\"id\":\"read\",\"review\":\"Is it sound?\",\"profile\":\"claude\"}]}";
    static const char simple[] = "{\"plan\":\"simple-1\",\"steps\":[{\"id\":\"implement\",\"agent\":\"Create greeting.txt.\"},"
        "{\"id\":\"check\",\"run\":[\"make\",\"check\"],\"needs\":[\"implement\"]}]}";
    struct plan_draft *d = calloc(1, sizeof(*d));
    if (!d) { check(false, "draft account memory"); return; }
    check(plan_draft_parse(schema, sizeof(schema) - 1U, d) && d->step_count == 3U && d->heads == 1U && d->minutes == 4U &&
          !strcmp(d->tools, "sh, profile:codex") && !d->writes[0], "a schema draft names its steps, heads, tools and time limit");
    check(!strcmp(d->steps[0].what, "starts a head on branch plan-smoke") && !strcmp(d->steps[1].what, "sh compose.sh") &&
          d->steps[1].command && !strcmp(d->steps[2].what, "Write the report."), "each schema step says what it does, the worker's instructions too");
    check(d->parallelism == 2U && !strcmp(d->steps[1].needs, "spawn") && !d->steps[0].needs[0] && !strcmp(d->steps[1].head, "plan-smoke") &&
          !strcmp(d->steps[2].agent, "codex"), "a schema draft names each step's needs, branch and agent, and how many run at once");
    check(plan_draft_parse(simple, sizeof(simple) - 1U, d) && d->step_count == 2U && !strcmp(d->steps[0].kind, "agent") &&
          !strcmp(d->steps[0].what, "Create greeting.txt.") && !strcmp(d->steps[1].what, "make check"),
          "a simple draft gives the agent's instructions and the command it runs");
    check(plan_draft_parse(asks, sizeof(asks) - 1U, d) && !strcmp(d->steps[1].kind, "human") && !strcmp(d->steps[1].what, "Is it right?") &&
          !strcmp(d->steps[1].agent, "asks you") && !d->steps[1].command, "a question for the user is shown as one, not as a command");
    check(!strcmp(d->steps[2].kind, "review") && !strcmp(d->steps[2].agent, "claude") && !strcmp(d->steps[2].what, "Is it sound?") &&
          !d->steps[2].command, "a review names its reviewer and what it looks at");
    check(!plan_draft_parse("{\"broken\":", 10U, d) && !plan_draft_parse("[]", 2U, d), "a draft that is not a plan object is not summarised");
    free(d);
}

/* Steps of the simple form follow each other unless they say otherwise: on a
 * branch of its own a step waits only for the last one there, and a merge
 * for every step it takes in. */
static void parallel_draft_cases(void) {
    static const char text[] = "{\"plan\":\"simple-1\",\"id\":\"dry-run\",\"steps\":["
        "{\"id\":\"flag\",\"agent\":\"Add the flag.\",\"branch\":\"b-flag\"},"
        "{\"id\":\"docs\",\"agent\":\"Describe it.\",\"branch\":\"b-docs\",\"profile\":\"codex\"},"
        "{\"id\":\"spell\",\"run\":[\"make\",\"spell\"],\"branch\":\"b-docs\"},"
        "{\"id\":\"join\",\"merge\":[\"flag\",\"spell\"]},{\"id\":\"check\",\"run\":[\"make\",\"check\"]}],"
        "\"done_when\":[{\"criterion\":\"passes\",\"check\":\"check\"}]}";
    struct plan_draft *d = calloc(1, sizeof(*d));
    if (!d) { check(false, "parallel draft memory"); return; }
    check(plan_draft_parse(text, sizeof(text) - 1U, d) && d->step_count == 5U && d->heads == 3U, "a simple draft counts the branches its steps name and the worker's");
    check(!d->steps[0].needs[0] && !d->steps[1].needs[0] && !strcmp(d->steps[2].needs, "docs"), "a step on its own branch waits only for the step before it there");
    check(!strcmp(d->steps[3].needs, "spell,flag") && !strcmp(d->steps[3].agent, "merge") && !strcmp(d->steps[3].what, "merges flag, spell"),
          "a merge step waits for every step it takes in");
    check(!strcmp(d->steps[3].head, "dry-run-work") && !strcmp(d->steps[4].head, "dry-run-work") && d->steps[4].check && !d->steps[2].check,
          "steps without a branch work on the plan's worker branch, and done_when names the check");
    free(d);
}

/* Text too long for the page is cut with the missing amount in words, so what
 * the user approves never looks shorter than it is. */
static void long_draft_cases(void) {
    char fill[1101], text[8000];
    struct plan_draft *d = calloc(1, sizeof(*d));
    if (!d) { check(false, "draft account memory"); return; }
    memset(fill, 'x', sizeof(fill) - 1U); fill[sizeof(fill) - 1U] = '\0';
    snprintf(text, sizeof(text), "{\"envelope\":{\"tools\":[\"sh\"],\"writes\":[\"a:%s\",\"b:src\"]},\"steps\":[{\"id\":\"a\",\"agent\":\"%s\"},"
        "{\"id\":\"b\",\"run\":[\"sh\",\"-c\",\"%s\",\"last\"]},{\"id\":\"c\",\"kind\":\"exec\",\"args\":{\"profile\":\"codex\",\"prompt\":\"%s\"}}]}",
        fill, fill, fill, fill);
    check(plan_draft_parse(text, strlen(text), d) && d->step_count == 3U, "a draft with long texts is read");
    check(!strncmp(d->steps[0].what, "xxxx", 4U) && strstr(d->steps[0].what, " more bytes]"), "long instructions are shown with how much is missing");
    check(!strncmp(d->steps[1].what, "sh -c xxxx", 10U) && strstr(d->steps[1].what, " more bytes]") && strstr(d->steps[1].what, "and 1 more"),
          "a long argument is shown cut and the ones after it are counted");
    check(!strncmp(d->steps[2].what, "xxxx", 4U) && strstr(d->steps[2].what, " more bytes]"), "a long prompt is shown with how much is missing");
    check(!strncmp(d->writes, "a:xxxx", 6U) && strstr(d->writes, " more bytes]") && strstr(d->writes, "and 1 more"), "a long write path is never dropped");
    free(d);
}

/* 62 agent steps on branches of their own and one that merges them all, with
 * the longest names Hydra accepts. */
static size_t largest_draft(char *text, size_t size, const char *profile) {
    size_t used, i;
    used = (size_t)snprintf(text, size, "{\"plan\":\"simple-1\",\"steps\":[");
    for (i = 0; i < 62U; i++) used += (size_t)snprintf(text + used, size - used, "{\"id\":\"s%063zu\",\"agent\":\"x\",\"branch\":\"b%zu\",\"profile\":\"%s\"},", i, i, profile);
    used += (size_t)snprintf(text + used, size - used, "{\"id\":\"join\",\"merge\":[\"s%063zu\"", (size_t)0);
    for (i = 1U; i < 62U; i++) used += (size_t)snprintf(text + used, size - used, ",\"s%063zu\"", i);
    return used + (size_t)snprintf(text + used, size - used, "]}]}");
}

static void full_draft_cases(void) {
    char text[16000], id[65], profile[65];
    size_t used, i, needs = 1U;
    struct plan_draft *d = calloc(1, sizeof(*d));
    if (!d) { check(false, "draft account memory"); return; }
    memset(profile, 'p', 64U); profile[64] = '\0';
    used = largest_draft(text, sizeof(text), profile);
    check(used < sizeof(text) && plan_draft_parse(text, used, d) && d->step_count == 63U, "a draft of the largest size is read");
    check(!strcmp(d->steps[0].agent, profile), "a profile name of 64 characters is shown whole");
    for (i = 0; d->steps[62].needs[i]; i++) needs += d->steps[62].needs[i] == ',';
    snprintf(id, sizeof(id), "s%063d", 61);
    check(needs == 62U && strstr(d->steps[62].needs, id), "a merge step waits for all of its steps");
    free(d);
}

/* What an approval authorizes never looks shorter than it is. */
static void long_summary_cases(void) {
    static const char budgets[] = "Budgets: parallelism 1; wall time 60 seconds; artifacts 1 bytes; heads 1; disk floor 1 MiB; retries 0; repairs 0\n";
    char text[2000], path[301], out[600];
    struct plan_summary s;
    memset(path, 'w', sizeof(path) - 1U); path[sizeof(path) - 1U] = '\0';
    snprintf(text, sizeof(text), "Tools: sh , %s , make\nDeclared repository writes: @spawned:* , main:%s\n%s", path, path, budgets);
    check(plan_summary_parse(text, strlen(text), &s) && !strcmp(s.tools, "sh, and 2 more"), "tools that do not fit are counted");
    check(!strcmp(s.writes, "@spawned:*, and 1 more"), "a write that does not fit is counted");
    plan_summary_consequences(&s, 1U, 1U, out, sizeof(out));
    check(!strstr(out, "only inside heads") && strstr(out, "may write @spawned:*, and 1 more"), "a write outside the heads is never called one inside them");
    snprintf(text, sizeof(text), "Declared repository writes: main:%s\n%s", path, budgets);
    check(plan_summary_parse(text, strlen(text), &s) && !strcmp(s.writes, "1 too long to show here"), "a single long write is still counted");
}

int main(void) {
    branch_cases();
    profile_cases();
    summary_cases();
    execution_cases();
    draft_cases();
    parallel_draft_cases();
    long_draft_cases();
    full_draft_cases();
    long_summary_cases();
    return failures ? 1 : 0;
}
