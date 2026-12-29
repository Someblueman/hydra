#define _XOPEN_SOURCE 700
#include "pty_support.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* What the periodic refresh costs when the control centre reads the state
 * store itself (as `hydra tui` starts it). git, tmux and the CLI are wrappers
 * that log every start, so the log is the count: the same handful of
 * processes per refresh for 4 heads and for 24, none of them the CLI. The
 * rationing of git is observed too: only the worktree whose count is on
 * screen is read, at the next refresh when its index, its head's records or
 * terminal, or a `hydra exec` run show that something was done, and every few
 * seconds when nothing does. A read that runs out of time leaves the last
 * good snapshot on screen, marked stale; one worktree git is slow in does
 * not. Workflow runs are asked of the
 * CLI only when their records changed or one has not ended. Observing head
 * activity rides on the refresh's one tmux command: the CLI is started once
 * per change of a head's activity and once in a while to say that someone is
 * watching, never per refresh or per head. A state the store already records
 * for a head starts no recorder at all, and heads nobody recorded yet are
 * recorded one per refresh, so opening the control centre on many heads is
 * not a burst of CLI processes. */

static char root[4096], build[4096], tui[4096], base[4096], hydra[4096], calls[4096], slow[4096];
static char slow_record[4096], slow_git[4096], activity[4096];
static char real_git[4096];
static char log_text[1 << 20];

#define S(keys) kt_send(&s, (keys))
#define U(marker, timeout) kt_until(&s, (marker), (timeout))
#define HAS(marker) kt_contains(&s, (marker))

/* A project with <count> running heads, each on its own real worktree. */
static const char project_script[] =
    "set -eu\n"
    "base=\"$1\"; count=\"$2\"; repo=\"$base/repo\"; home=\"$base/home\"\n"
    "project=project_00000000000000c0\n"
    "put() { printf '%s\\n' \"$2\" > \"$1\"; }\n"
    "mkdir -p \"$repo\" \"$home\"\n"
    "git -C \"$repo\" init -q -b main\n"
    "put \"$repo/tracked.txt\" one\n"
    "git -C \"$repo\" add tracked.txt\n"
    "git -C \"$repo\" -c user.name=Test -c user.email=test@example.com commit -q -m fixture\n"
    "mkdir -p \"$repo/.git/hydra\"\n"
    "put \"$repo/.git/hydra/project-id\" \"$project\"\n"
    "records=\"$home/state/v2/projects/$project\"\n"
    "mkdir -p \"$records/heads\"\n"
    "put \"$home/state/v2/schema-version\" 2\n"
    "put \"$records/project-id\" \"$project\"\n"
    "put \"$records/repo-root\" \"$repo\"\n"
    "i=1\n"
    "while [ \"$i\" -le \"$count\" ]; do\n"
    "    id=\"$(printf '%016x' \"$i\")\"\n"
    "    head=\"$records/heads/head_$id\"; instance=\"$head/instances/instance_$id\"\n"
    "    mkdir -p \"$instance\" \"$head/events\"\n"
    "    git -C \"$repo\" worktree add -q \"$base/trees/$i\" -b \"work-$i\"\n"
    "    put \"$head/head-id\" \"head_$id\"\n"
    "    put \"$head/branch\" \"work-$i\"\n"
    "    put \"$head/session\" \"session-$i\"\n"
    "    put \"$head/terminal-mode\" interactive\n"
    "    put \"$head/profile\" none\n"
    "    put \"$head/group\" -\n"
    "    put \"$head/created-at\" 100\n"
    "    put \"$head/dependencies\" -\n"
    "    put \"$head/pr\" -\n"
    "    put \"$head/current-instance\" \"instance_$id\"\n"
    "    put \"$head/desired-state\" running\n"
    "    put \"$head/worktree\" \"$base/trees/$i\"\n"
    "    put \"$instance/instance-id\" \"instance_$id\"\n"
    "    put \"$instance/session\" \"session-$i\"\n"
    "    put \"$instance/terminal-mode\" interactive\n"
    "    put \"$instance/observed-status\" idle\n"
    "    put \"$instance/observed-confidence\" exact\n"
    "    : > \"$head/events/events.jsonl\"\n"
    "    i=$((i + 1))\n"
    "done\n";

/* One recorded run of two steps in the project, in the given state. */
static const char run_script[] =
    "set -eu\n"
    "run=\"$1/home/state/v2/projects/project_00000000000000c0/workflows/runs/run_00000000000000a1\"\n"
    "put() { printf '%s\\n' \"$2\" > \"$1.new\"; mv \"$1.new\" \"$1\"; }\n"
    "mkdir -p \"$run/steps/build\" \"$run/steps/check\"\n"
    "put \"$run/workflow-id\" release\n"
    "put \"$run/state\" \"$2\"\n"
    "put \"$run/created-at\" 100\n"
    "put \"$run/project-id\" project_00000000000000c0\n"
    "printf 'step\\tbuild\\tcommand\\t-\\t\\t\\t-\\t-\\t\\t-\\nstep\\tcheck\\tcommand\\tbuild\\t\\t\\t-\\t-\\t\\t-\\n' > \"$run/graph.tsv\"\n"
    "put \"$run/steps/build/state\" succeeded\n"
    "put \"$run/steps/build/attempts\" 1\n"
    "put \"$run/steps/check/state\" succeeded\n"
    "put \"$run/steps/check/attempts\" 1\n";

static const char git_script[] = "#!/bin/sh\nprintf 'git %s\\n' \"$*\" >> \"$RC_CALLS\"\n"
    "case \"$*\" in */trees/2\\ status*) if [ -f \"$RC_SLOW_GIT\" ]; then exec sleep 30; fi ;; esac\n"
    "exec \"$RC_GIT\" \"$@\"\n";
/* An activity recorder also logs when it has finished, and can be slowed
 * down so that one is still running when the control centre quits. The slow
 * one only sleeps: quitting waits two seconds, which the CLI on a busy
 * machine can use up by itself. */
static const char hydra_script[] =
    "#!/bin/sh\n"
    "printf 'hydra %s\\n' \"$*\" >> \"$RC_CALLS\"\n"
    "[ \"${1:-}:${2:-}\" = adapter:activity ] || exec \"$RC_HYDRA\" \"$@\"\n"
    "if [ -f \"$RC_SLOW_RECORD\" ]; then sleep 0.5; status=0; else \"$RC_HYDRA\" \"$@\"; status=$?; fi\n"
    "printf 'recorded %s %s\\n' \"$3\" \"$status\" >> \"$RC_CALLS\"\n"
    "exit \"$status\"\n";
static const char tmux_script[] =
    "#!/bin/sh\n"
    "printf 'tmux %s\\n' \"$*\" >> \"$RC_CALLS\"\n"
    "if [ \"${1:-}\" = list-sessions ] && [ -f \"$RC_SLOW\" ]; then sleep 30; fi\n"
    "exec \"$RC_TMUX\" \"$@\"\n";

static void executable(const char *name, const char *text) {
    char path[8192];
    kt_format(path, sizeof(path), "%s/bin/%s", base, name);
    kt_executable(path, text);
}

/* The wrappers, once: they outlive each project built under base. */
static void wrappers(void) {
    char value[16384];
    const char *find[] = {"sh", "-c", "command -v git", NULL};
    kt_paths(root, sizeof(root), build, sizeof(build));
    kt_format(tui, sizeof(tui), "%s/hydra-tui", build);
    kt_temp(base, sizeof(base), "hydra-refresh-cost");
    CHECK(kt_command(NULL, NULL, real_git, sizeof(real_git), 5, find) == 0, "git available");
    real_git[strcspn(real_git, "\n")] = 0;
    kt_format(value, sizeof(value), "%s/bin", base);
    kt_mkdir(value);
    executable("git", git_script);
    executable("tmux", tmux_script);
    executable("hydra", hydra_script);
    kt_format(hydra, sizeof(hydra), "%s/bin/hydra", base);
    kt_format(calls, sizeof(calls), "%s/calls", base);
    kt_format(slow, sizeof(slow), "%s/tmux-is-slow", base);
    kt_environment("RC_GIT", real_git);
    kt_environment("RC_CALLS", calls);
    kt_environment("RC_SLOW", slow);
    kt_format(slow_git, sizeof(slow_git), "%s/git-is-slow", base);
    kt_environment("RC_SLOW_GIT", slow_git);
    kt_format(slow_record, sizeof(slow_record), "%s/recording-is-slow", base);
    kt_environment("RC_SLOW_RECORD", slow_record);
    kt_format(activity, sizeof(activity), "%s/window-activity", base);
    kt_format(value, sizeof(value), "%s/bin/hydra", root);
    kt_environment("RC_HYDRA", value);
    kt_format(value, sizeof(value), "%s/tests/fixtures/tui/fake-bin/tmux", root);
    kt_environment("RC_TMUX", value);
    kt_format(value, sizeof(value), "%s/bin:%s", base, getenv("PATH") ? getenv("PATH") : "");
    kt_environment("PATH", value);
    kt_environment("TERM", "xterm-256color");
    kt_environment("HYDRA_NONINTERACTIVE", "1");
    unsetenv("TMUX");
    unsetenv("HYDRA_STATE_V2_ROOT");
}

/* Builds the project under <base>/<name>; every head's session is live. */
static void build_project(const char *name, int heads, char *project, size_t capacity) {
    char count[16], sessions[4096] = "", home[8192];
    const char *make[] = {"sh", "-c", project_script, "sh", project, count, NULL};
    int i;
    kt_format(project, capacity, "%s/%s", base, name);
    kt_format(count, sizeof(count), "%d", heads);
    kt_mkdir(project);
    kt_command_ok(NULL, make);
    for (i = 1; i <= heads; i++) {
        size_t used = strlen(sessions);
        kt_format(sessions + used, sizeof(sessions) - used, "%ssession-%d", i > 1 ? "," : "", i);
    }
    kt_environment("FAKE_TMUX_SESSIONS", sessions);
    kt_format(home, sizeof(home), "%s/home", project);
    kt_environment("HYDRA_HOME", home);
}

static void open_session(struct kt_session *s, const char *project) {
    const char *argv[] = {tui, "--hydra", hydra, "--view", "work", NULL};
    char repo[8192];
    kt_format(repo, sizeof(repo), "%s/repo", project);
    kt_write(calls, "");
    kt_open_terminal(s, argv, 140, 40, repo);
    kt_until(s, "work-1", 10);
}

static void open_project(struct kt_session *s, const char *name, int heads, char *project, size_t capacity) {
    build_project(name, heads, project, capacity);
    open_session(s, project);
}

static void record_run(const char *project, const char *state) {
    const char *make[] = {"sh", "-c", run_script, "sh", project, state, NULL};
    kt_command_ok(NULL, make);
}

/* Lines of the call log that begin with prefix and contain needle. */
static int logged(const char *prefix, const char *needle) {
    const char *line;
    int count = 0;
    kt_read(calls, log_text, sizeof(log_text));
    for (line = log_text; *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : line + strlen(line)) {
        const char *end = strchr(line, '\n');
        const char *found = strstr(line, needle);
        if (!strncmp(line, prefix, strlen(prefix)) && found && (!end || found < end)) count++;
    }
    return count;
}

struct cost { int refreshes, git, tmux, hydra, captures; };

/* Watches whole refreshes: the log is cleared between two of them and read
 * between two later ones. */
static struct cost watch(struct kt_session *s, double seconds) {
    struct cost c;
    double end = kt_now() + 10;
    /* A refresh lists the sessions, then reads worktrees and captures the
     * selected head. A second after it began, half way to the next one, none
     * of its commands is still to be logged. */
    kt_write(calls, "");
    while (!logged("tmux ", "list-sessions") && kt_now() < end) kt_pump(s, 0.05);
    kt_pump(s, 1.0);
    kt_write(calls, "");
    kt_pump(s, seconds);
    c.refreshes = logged("tmux ", "list-sessions");
    c.git = logged("git ", "");
    c.tmux = logged("tmux ", "");
    c.hydra = logged("hydra ", "");
    c.captures = logged("tmux ", "capture-pane");
    return c;
}

/* Besides the one command that observes every session, a refresh reads the
 * selected head's latest output for Work's conversation: one capture of that
 * head, never one per head. */
static void cost_bounded(const struct cost *c) {
    CHECK(c->tmux - c->captures == c->refreshes, "one tmux command per refresh, for every session at once");
    CHECK(c->captures <= c->refreshes, "one capture of the selected head per refresh at most");
    CHECK(c->hydra == 0, "the CLI is not started for a refresh");
    CHECK(c->git <= c->refreshes, "git reads at most the worktree on screen per refresh");
}

/* Moving through the list reads the newly selected head's output, not that
 * of every row passed over: a read in flight is followed by one more for the
 * newest selection. */
static void preview_follows(struct kt_session *s) {
    int moved, captures;
    kt_pump(s, 1.0);
    kt_write(calls, "");
    kt_send(s, "jjjjjjjjjjjjjjjjjjjj");
    kt_pump(s, 2.5);
    moved = logged("tmux ", "list-sessions");
    captures = logged("tmux ", "capture-pane");
    printf("20 moves and %d refreshes: %d captures\n", moved, captures);
    CHECK(captures >= 1 && captures <= moved + 3, "the preview follows the selection without a capture per row");
    CHECK(moved <= 5, "a held key does not start a refresh per row");
}

static struct cost steady_cost(const char *name, int heads) {
    struct kt_session s;
    struct cost c;
    char project[4096];
    open_project(&s, name, heads, project, sizeof(project));
    c = watch(&s, 6.0);
    printf("%d heads: %d refreshes started %d git, %d tmux (%d captures) and %d CLI processes\n", heads, c.refreshes, c.git,
           c.tmux, c.captures, c.hydra);
    CHECK(c.refreshes >= 2 && c.refreshes <= 4, "the refresh keeps its two-second cadence");
    cost_bounded(&c);
    kt_close(&s, "q", 0, 0);
    return c;
}

static void changed_index(const char *project, int tree) {
    char path[8192];
    const char *add[] = {real_git, "-C", path, "add", "staged.txt", NULL};
    kt_format(path, sizeof(path), "%s/trees/%d/staged.txt", project, tree);
    kt_write(path, "staged\n");
    kt_format(path, sizeof(path), "%s/trees/%d", project, tree);
    kt_command_ok(NULL, add);
}

static int tree_reads(const char *project, int tree) {
    char needle[8192];
    kt_format(needle, sizeof(needle), "-C %s/trees/%d status", project, tree);
    return logged("git ", needle);
}

static int all_reads(void) { return logged("git ", " status --short"); }

/* Seconds until the screen shows a text. */
static double shown_after(struct kt_session *s, const char *marker, double limit) {
    double start = kt_now();
    kt_until(s, marker, limit);
    return kt_now() - start;
}

static void untracked(const char *project, int tree, const char *name) {
    char path[8192];
    kt_format(path, sizeof(path), "%s/trees/%d/%s", project, tree, name);
    kt_write(path, "new\n");
}

/* The other 23 worktrees are not read, whatever happens in them, until their
 * head is selected; then at once. */
static void hidden_worktrees(struct kt_session *s, const char *project) {
    int tree, hidden = 0;
    double waited;
    kt_write(calls, "");
    changed_index(project, 2);
    changed_index(project, 20);
    kt_pump(s, 6.5);
    for (tree = 2; tree <= 24; tree++) hidden += tree_reads(project, tree);
    CHECK(hidden == 0, "a worktree that is not on screen is not read, changed or not");
    kt_send(s, "j");
    waited = shown_after(s, "1 file changed", 1.9);
    printf("a head selected: its count after %.2f s\n", waited);
    CHECK(tree_reads(project, 2) >= 1 && tree_reads(project, 20) == 0, "the head that came on screen is read, and only it");
    kt_send(s, "k");
    kt_until(s, "0 files in the worktree", 4);
}

/* A headless head in a project without a workflow run has no output: Work says
 * so at every refresh without asking the CLI. The first run changes that. */
static void empty_output(void) {
    struct kt_session s;
    struct cost c;
    char project[4096], record[8192];
    build_project("headless", 2, project, sizeof(project));
    kt_format(record, sizeof(record), "%s/home/state/v2/projects/project_00000000000000c0/heads/head_%016x/terminal-mode", project, 1U);
    kt_write(record, "headless\n");
    kt_format(record, sizeof(record), "%s/home/state/v2/projects/project_00000000000000c0/heads/head_%016x/desired-state", project, 1U);
    kt_write(record, "headless\n");
    open_session(&s, project);
    U("No workflow step has run on work-1 yet", 6);
    c = watch(&s, 6.0);
    printf("a headless head without output: %d CLI processes in %d refreshes\n", c.hydra, c.refreshes);
    CHECK(c.refreshes >= 2 && c.hydra == 0, "output that cannot be there is not asked for");
    CHECK(HAS("No workflow step has run on work-1 yet"), "Work goes on saying that there is none");
    record_run(project, "running");
    kt_pump(&s, 3.0);
    CHECK(logged("hydra ", "tui --head-output work-1") >= 1, "with a run in the project its output is asked for");
    kt_close(&s, "q", 0, 0);
    puts("PASS empty output: known without the CLI until a run is recorded");
}

/* The rules git is rationed by, at 24 heads. tmux says nothing of window
 * activity here, so the worktree on screen is read at every refresh. */
static void rationing(void) {
    struct kt_session s;
    struct cost c;
    char project[4096];
    open_project(&s, "rationed", 24, project, sizeof(project));
    c = watch(&s, 6.0);
    CHECK(tree_reads(project, 1) == c.refreshes, "without word of its terminal the worktree on screen is read at every refresh");
    cost_bounded(&c);
    hidden_worktrees(&s, project);
    /* An uncommitted file in the selected worktree shows at the next refresh. */
    untracked(project, 1, "untracked.txt");
    U("1 file changed", 4);
    preview_follows(&s);
    kt_pump(&s, 1.0);
    S("2");
    kt_pump(&s, 1.0);
    kt_write(calls, "");
    kt_pump(&s, 4.6);
    CHECK(logged("tmux ", "list-sessions") >= 2 && all_reads() == 0, "a screen that shows no count reads no worktree");
    kt_close(&s, "q", 0, 0);
    puts("PASS rationing: only the worktree on screen, at once when it comes there");
}

/* When each session's window last produced output, as the fake tmux says it. */
static void window_activity(const char *first, long long others) {
    char text[512];
    kt_format(text, sizeof(text), "session-1 %s\nsession-2 %lld\nsession-3 %lld\n", first, others, others - 1);
    kt_write(activity, text);
}

/* One `hydra exec` run of the project at work, or ended. */
static void exec_run(const char *project, bool working) {
    char run[8192], path[8300], pid[32];
    kt_format(path, sizeof(path), "%s/home/state/v2/projects/project_00000000000000c0/exec", project);
    kt_mkdir(path);
    kt_format(run, sizeof(run), "%s/run_00000000000000e1", path);
    if (working) kt_mkdir(run);
    kt_format(path, sizeof(path), "%s/worker-pids", run);
    kt_format(pid, sizeof(pid), "%ld\n", (long)getpid());
    if (working) kt_write(path, pid);
    else CHECK(!unlink(path), "the run has ended");
}

/* A head that prints nothing: its worktree is read every third refresh, and
 * at the next one when something shows that work was done in it. */
static void quiet_worktree(void) {
    struct kt_session s;
    struct cost c;
    char project[4096], events[8192];
    long long silent_since = (long long)time(NULL) - 300;
    int reads;
    window_activity("100", silent_since);
    kt_environment("FAKE_TMUX_ACTIVITY", activity);
    open_project(&s, "quiet", 3, project, sizeof(project));
    U("0 files in the worktree", 8);
    c = watch(&s, 12.0);
    reads = tree_reads(project, 1);
    printf("a quiet head: %d reads in %d refreshes\n", reads, c.refreshes);
    CHECK(reads >= 1 && reads * 2 <= c.refreshes, "a quiet worktree is read every third refresh");
    /* From outside, without a trace: a bounded time later. */
    untracked(project, 1, "a.txt");
    printf("a silent change shows after %.1f s\n", shown_after(&s, "1 file changed", 9));
    /* What follows shows before the worktree's turn would come: 4 s after a
     * read at the latest, where the turn comes at 6 s. */
    untracked(project, 1, "b.txt");
    window_activity("now", silent_since);
    U("2 files changed", 4);
    window_activity("100", silent_since);
    U("2 files changed", 1);
    kt_format(events, sizeof(events), "%s/home/state/v2/projects/project_00000000000000c0/heads/head_%016x/events/events.jsonl", project, 1U);
    untracked(project, 1, "c.txt");
    kt_write(events, "{\"type\":\"gate.passed\"}\n");
    U("3 files changed", 4);
    exec_run(project, true);
    kt_pump(&s, 2.5);
    c = watch(&s, 4.0);
    CHECK(tree_reads(project, 1) == c.refreshes, "while hydra exec works the worktree is read at every refresh");
    untracked(project, 1, "d.txt");
    exec_run(project, false);
    U("4 files changed", 4);
    kt_pump(&s, 2.5);
    untracked(project, 1, "e.txt");
    S("\022");
    U("5 files changed", 1.5);
    kt_close(&s, "q", 0, 0);
    CHECK(!unlink(activity), "activity fixture removed");
    unsetenv("FAKE_TMUX_ACTIVITY");
    puts("PASS quiet: a silent worktree every third refresh, at the next one after output, a record, hydra exec, or ctrl+r");
}

/* tmux does not answer: the refresh gives up after its budget, and says so. */
static void slow_read(void) {
    struct kt_session s;
    char project[4096];
    open_project(&s, "slow", 2, project, sizeof(project));
    U("\xe2\x97\x8f live", 5);
    kt_write(slow, "");
    U("last good snapshot", 16);
    CHECK(HAS("work-1") && HAS("work-2"), "the last good snapshot stays on screen");
    S("?");
    U("KEYBOARD HELP", 1);
    S("?");
    CHECK(!unlink(slow), "tmux answers again");
    U("\xe2\x97\x8f live", 16);
    kt_close(&s, "q", 0, 0);
    puts("PASS slow read: stale after the budget, last good snapshot kept, keys answered, live again");
}

/* git does not answer in one worktree: the heads are listed all the same,
 * that worktree says so, and the refreshes after it do not wait for it. */
static void slow_worktree(void) {
    struct kt_session s;
    char project[4096];
    int asked;
    kt_write(slow_git, "");
    open_project(&s, "slow-git", 3, project, sizeof(project));
    U("work-3", 9);
    CHECK(HAS("work-1") && HAS("work-2") && !HAS("last good snapshot"), "every head is listed");
    CHECK(tree_reads(project, 2) == 0, "a worktree that is not on screen is not asked");
    S("j");
    U("not counted yet", 4);
    kt_pump(&s, 7.0);
    asked = tree_reads(project, 2);
    CHECK(asked == 1, "the slow worktree is asked once and then left alone");
    CHECK(HAS("not counted yet") && !HAS("last good snapshot"), "its changes are not said to be none");
    S("k");
    U("0 files in the worktree", 4);
    CHECK(!unlink(slow_git), "git answers again");
    kt_close(&s, "q", 0, 0);
    puts("PASS slow git: heads listed, the slow worktree named and left alone");
}

/* A run that has ended is read from the CLI once and again only when its
 * records change; a run that has not ended is read at every refresh. */
static void workflow_reads(void) {
    struct kt_session s;
    char project[4096];
    build_project("runs", 2, project, sizeof(project));
    record_run(project, "succeeded");
    open_session(&s, project);
    kt_pump(&s, 3.0);
    kt_write(calls, "");
    kt_pump(&s, 6.0);
    CHECK(logged("hydra ", "") == 0, "an ended, unchanged run and unchanged workspace links are not asked of the CLI again");
    /* The run is a row after the two heads; its Run page names its state. */
    S("jj");
    U("succeeded \xc2\xb7 2 of 2 done", 4);
    record_run(project, "failed");
    U("failed \xc2\xb7 2 of 2 done", 5);
    /* The CLI calls a run without a live owner stale: only it can tell. */
    record_run(project, "running");
    U("stale \xc2\xb7 2 of 2 done", 5);
    kt_pump(&s, 1.0);
    kt_write(calls, "");
    kt_pump(&s, 4.6);
    printf("a run that has not ended: %d workflow reads in two refreshes\n", logged("hydra ", "workflow tui-data"));
    CHECK(logged("hydra ", "workflow tui-data") >= 2, "a run that has not ended is read at every refresh");
    kt_close(&s, "q", 0, 0);
    puts("PASS workflow reads: ended runs once, again when a record changes; unended runs every refresh");
}

/* Inbox: a project whose runs have all ended has nothing new to answer until
 * a record changes, and its requests are not read again before that. The
 * marks another window makes are looked at every 30 seconds with them. */
static void inbox_reads(void) {
    struct kt_session s;
    char project[4096];
    build_project("inbox", 2, project, sizeof(project));
    record_run(project, "succeeded");
    open_session(&s, project);
    S("2");
    kt_pump(&s, 5.0);
    kt_write(calls, "");
    kt_pump(&s, 9.0);
    printf("Inbox, runs ended: %d CLI processes in 9 s\n", logged("hydra ", "attention"));
    CHECK(logged("tmux ", "list-sessions") >= 3 && logged("hydra ", "attention") <= 2, "ended, unchanged runs are not read again for Inbox");
    kt_write(calls, "");
    S("\022");
    kt_pump(&s, 1.0);
    CHECK(logged("hydra ", "tui --attention-data") >= 1, "ctrl+r reads them");
    kt_pump(&s, 2.0);
    kt_write(calls, "");
    record_run(project, "failed");
    kt_pump(&s, 2.6);
    CHECK(logged("hydra ", "tui --attention-data") >= 1, "runs whose records changed are read at the next refresh");
    record_run(project, "running");
    kt_pump(&s, 2.5);
    kt_write(calls, "");
    kt_pump(&s, 4.6);
    CHECK(logged("hydra ", "tui --attention-data") >= 2, "a run that has not ended can ask at any time: it is read at every refresh");
    kt_close(&s, "q", 0, 0);
    puts("PASS inbox: read at every refresh only while a run can ask something");
}

/* The activity.changed events in one head instance's activity log that
 * carry text. */
static int recorded_events(const char *project, int head, const char *text) {
    static char log[1 << 16];
    char path[8192];
    const char *at;
    int count = 0;
    kt_format(path, sizeof(path),
              "%s/home/state/v2/projects/project_00000000000000c0/heads/head_%016x/instances/instance_%016x/activity.jsonl",
              project, (unsigned)head, (unsigned)head);
    if (!kt_exists(path)) return 0;
    kt_read(path, log, sizeof(log));
    for (at = strstr(log, "\"type\":\"activity.changed\""); at; at = strstr(at + 1, "\"type\":\"activity.changed\"")) {
        const char *end = strchr(at, '\n'), *found = strstr(at, text);
        if (found && (!end || found < end)) count++;
    }
    return count;
}

static void activity_opening(struct kt_session *s, double *waited) {
    while (*waited < 20 && !logged("hydra ", "adapter activity")) { kt_pump(s, 0.2); *waited += 0.2; }
    CHECK(logged("hydra ", "adapter activity") >= 1 && logged("hydra ", "adapter activity") <= logged("tmux ", "list-sessions"),
          "opening on heads nobody recorded starts one recorder per refresh, not one per head");
}

/* Three silent heads nobody recorded yet are each recorded as quiet once,
 * one per refresh rather than all at once; after that refreshes go on and the
 * CLI is asked only to note that someone is watching. */
static void activity_steady(struct kt_session *s, const char *project, long long silent_since) {
    char since[64];
    double waited = 0;
    kt_format(since, sizeof(since), "\"state\":\"quiet\",\"since\":%lld,", silent_since);
    activity_opening(s, &waited);
    while (waited < 20 && logged("recorded ", " 0") < 3) { kt_pump(s, 0.5); waited += 0.5; }
    kt_pump(s, 2.5);
    CHECK(logged("recorded ", " 0") == 3, "the first state of every head is recorded once");
    CHECK(recorded_events(project, 1, since) == 1, "a quiet head is recorded with the moment its output stopped");
    CHECK(recorded_events(project, 2, "\"source\":\"tmux\",\"confidence\":\"inferred\"") == 1, "the record says it is inferred from tmux");
}

static void activity_unchanged(struct kt_session *s) {
    struct cost c = watch(s, 6.0);
    /* Work's conversation reads the selected head's output (cost_bounded). */
    CHECK(c.refreshes >= 2 && c.tmux - c.captures == c.refreshes, "observing three heads adds no tmux command to a refresh");
    CHECK(c.captures <= c.refreshes, "one capture of the selected head per refresh at most");
    CHECK(logged("hydra ", "adapter activity") == 0, "an unchanged head starts no recorder");
    CHECK(c.hydra <= 1 && c.hydra == logged("hydra ", "adapter watch"), "the CLI is started only to note the observer, not per refresh");
}

static void activity_changed_once(const char *project) {
    CHECK(logged("hydra ", "adapter activity") == 1, "a change starts exactly one recorder");
    CHECK(logged("hydra ", "adapter activity work-1") == 1, "the recorder is for the head that changed");
    CHECK(recorded_events(project, 1, "\"state\":\"active\"") == 1, "the change is in the instance's activity log");
    CHECK(recorded_events(project, 2, "\"state\":\"active\"") == 0, "the other heads record nothing");
}

/* One head starts producing output and keeps going: one recorder, once. */
static void activity_change(struct kt_session *s, const char *project, long long silent_since) {
    double waited = 0;
    kt_write(calls, "");
    window_activity("now", silent_since);
    while (waited < 15 && !logged("recorded ", "work-1 0")) { kt_pump(s, 0.5); waited += 0.5; }
    CHECK(waited >= 3.5, "output shorter than four seconds is not yet a change");
    kt_pump(s, 4.5);
    activity_changed_once(project);
}

/* The active head pauses for less than ten seconds and goes on: a spinner
 * pause is not a pair of changes. */
static void activity_pause(struct kt_session *s, const char *project, long long silent_since) {
    char paused[32];
    kt_write(calls, "");
    kt_format(paused, sizeof(paused), "%lld", (long long)time(NULL));
    window_activity(paused, silent_since);
    kt_pump(s, 7.0);
    window_activity("now", silent_since);
    kt_pump(s, 3.0);
    CHECK(logged("hydra ", "adapter activity") == 0, "a pause shorter than ten seconds starts no recorder");
    CHECK(recorded_events(project, 1, "\"state\":\"quiet\"") == 1, "the paused head is still recorded quiet only once");
}

static void recorder_started(struct kt_session *s) {
    double end = kt_now() + 20;
    while (!logged("hydra ", "adapter activity")) {
        CHECK(kt_now() < end, "a recorder is started");
        kt_pump(s, 0.2);
    }
}

/* Inferred head activity: observed with the refresh's own tmux command and
 * recorded through the CLI once per change; quitting waits for recorders that
 * are still appending and leaves none behind. */
static void activity_observed(void) {
    struct kt_session s;
    char project[4096];
    long long silent_since = (long long)time(NULL) - 300;
    char first[32];
    kt_format(first, sizeof(first), "%lld", silent_since);
    window_activity(first, silent_since);
    kt_environment("FAKE_TMUX_ACTIVITY", activity);
    open_project(&s, "activity", 3, project, sizeof(project));
    activity_steady(&s, project, silent_since);
    activity_unchanged(&s);
    activity_change(&s, project, silent_since);
    activity_pause(&s, project, silent_since);
    kt_close(&s, "q", 0, 0);
    /* A second observer finds two heads quiet as recorded, which it reads
     * from the store and starts nothing for, and one whose output has
     * stopped: the recorder it starts is still running when it is asked to
     * quit. */
    kt_format(first, sizeof(first), "%lld", silent_since + 200);
    window_activity(first, silent_since);
    kt_write(slow_record, "");
    open_session(&s, project);
    recorder_started(&s);
    kt_close(&s, "q", 0, 0);
    CHECK(logged("hydra ", "adapter activity") == 1 && logged("hydra ", "adapter activity work-1") == 1,
          "a recorder was running at quit, for the one head whose state is not the recorded one");
    CHECK(logged("hydra ", "adapter activity") == logged("recorded ", ""), "quitting waits for running recorders and leaves none behind");
    CHECK(recorded_events(project, 2, "\"state\":\"quiet\"") == 1, "a state another observer recorded is not recorded twice");
    CHECK(!unlink(slow_record) && !unlink(activity), "activity fixtures removed");
    unsetenv("FAKE_TMUX_ACTIVITY");
    puts("PASS activity: no process per refresh, one recorder per change, none without or for a short pause, none left at quit");
}

static void refresh_cost(void) {
    struct cost few = steady_cost("few", 4), many = steady_cost("many", 24);
    CHECK(many.git * few.refreshes <= (few.git + few.refreshes) * many.refreshes,
          "24 heads cost at most one more process per refresh than 4 heads");
    puts("PASS cost: a refresh starts the same few processes for 4 and for 24 heads, and never the CLI");
}

/* Runs every case, or the one named. Each run has fixtures and a call log of
 * its own, so make test-tui-pty runs the cases side by side. */
int main(int argc, char **argv) {
    static const struct { const char *name; void (*run)(void); } cases[] = {
        {"cost", refresh_cost}, {"rationing", rationing}, {"empty-output", empty_output}, {"quiet", quiet_worktree}, {"workflow-reads", workflow_reads},
        {"inbox", inbox_reads}, {"activity", activity_observed}, {"slow-read", slow_read}, {"slow-git", slow_worktree},
    };
    size_t i;
    int ran = 0;
    kt_init();
    wrappers();
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        if (argc > 1 && strcmp(argv[1], cases[i].name)) continue;
        cases[i].run();
        ran++;
    }
    kt_remove(base);
    CHECK(ran > 0, "the named case exists");
    return 0;
}
