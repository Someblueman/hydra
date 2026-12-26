#define _XOPEN_SOURCE 700
/* Remote setup journeys through the real native control centre (U10). A
 * scripted `hydra remote` (tests/fixtures/tui/setup/fake-hydra-setup.sh)
 * replays recorded envelopes with the CLI's exit codes; the checks read the
 * reconstructed terminal and the fake's argv log, never the TUI's state.
 * HTML and text captures land in $BUILD_DIR/remote-setup-evidence. */
#include "fake_cli_support.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>

static char root[4096], build[4096], base[4096], tui[4096];
static const char *fingerprint = "SHA256:nThbg6kXUpJWGl7E1IGOCspRomTxdCARLviKw6E5SY8";
/* Plan hashes of the recorded provision and installer plans. */
static char provision_hash[80], install_hash[80], project_hash[80];

static void plan_hash(const char *file, char *out, size_t size) {
    char path[4096];
    kt_format(path, sizeof(path), "%s/tests/fixtures/tui/setup/%s", root, file);
    recorded_digest(path, "plan_sha256", out, size);
}

static bool flagged(const char *name) {
    char path[4096];
    kt_format(path, sizeof(path), "%s/%s", state, name);
    return kt_exists(path);
}

static void reset(const char *const *flags) {
    fresh_state();
    for (; *flags; flags++) flag(*flags);
    flag("calls.log");
}

/* Screens repaint incrementally; wait for each marker rather than sample. */
static void see(struct kt_session *s, const char *text) { kt_until(s, text, 3); }

static void launch(struct kt_session *s, int cols, int rows) {
    const char *argv[] = {tui, NULL};
    kt_format(label, sizeof(label), "%dx%d", cols, rows);
    kt_open_terminal(s, argv, cols, rows, base);
    kt_until(s, "0 heads", 8);
    capture(s, "01-entry");
}

/* The ordinary control centre: 3 opens Hosts, A adds a host. */
static void add_host(struct kt_session *s) {
    kt_send(s, "3");
    kt_until(s, "+ Add a host", 4);
    capture(s, "02-hosts");
    kt_send(s, "A");
    kt_until(s, "Hydra connects with your own SSH", 4);
    kt_send(s, "deploy@ovh.example.net\tovh");
    kt_until(s, "deploy@ovh.example.net", 3);
    capture(s, "03-form");
    kt_send(s, "\r");                      /* Enter on the name moves to the SSH config field */
    kt_send(s, "\r");                      /* Enter on the last field starts setup */
}

static void trust_key(struct kt_session *s) {
    char expected[512];
    kt_until(s, "Trust the host key of ovh?", 6);
    see(s, fingerprint); see(s, "known_hosts");
    capture(s, "04-trust-key");
    kt_send(s, "no\r");
    kt_until(s, "Type yes (the whole word)", 3);
    CHECK(!called("trust-key"), "a wrong confirmation runs nothing");
    kt_send(s, "\x7f\x7fyes\r");
    kt_until(s, "Missing requirements on ovh", 6);
    kt_format(expected, sizeof(expected), "trust-key ovh --fingerprint %s --json", fingerprint);
    CHECK(called(expected), "typed yes trusts exactly the shown fingerprint");
    CHECK(called("preflight ovh --json"), "the guided flow checks requirements as their own step");
}

/* Missing tmux stops the guided run (heads cannot run there) until Enter;
 * other warnings, such as a group-writable umask, do not. */
static void requirements(struct kt_session *s, bool no_tmux) {
    see(s, "BLOCKS"); see(s, "install git (for example");
    capture(s, "05-preflight-blocked");
    flag("git_fixed");
    kt_send(s, "\r");
    if (no_tmux) {
        kt_until(s, "Heads cannot run on ovh yet", 6);
        CHECK(!called("setup ovh --json"), "the pause runs nothing further");
        capture(s, "05b-heads-paused");
        kt_send(s, "\r");
    }
    kt_until(s, "Install Hydra on ovh", 6);
    CHECK(no_tmux || !kt_contains(s, "Heads cannot run"), "other warnings do not pause setup");
    see(s, "pinned: its digest is recorded");
    capture(s, "06-provision-plan");
}

static void provision(struct kt_session *s) {
    char expected[512];
    kt_send(s, "n");
    kt_until(s, "Not approved: nothing was changed", 3);
    CHECK(!called("provision ovh"), "declining runs nothing");
    capture(s, "07-declined");
    kt_send(s, "\r");
    kt_until(s, "Install Hydra on ovh", 6);
    kt_send(s, "y");
    kt_until(s, "Agents on ovh", 8);
    kt_format(expected, sizeof(expected), "provision ovh --approve %s --json", provision_hash);
    CHECK(called(expected), "approval runs the reviewed plan hash");
    CHECK(called("agents ovh --json"), "the agent inventory is shown after provisioning");
    see(s, "Install claude");
    capture(s, "08-agents");
    kt_send(s, "j");
    kt_until(s, "\xe2\x96\x8c Install claude", 3);
    kt_send(s, "\r");
    kt_until(s, "Install claude on ovh", 8);
    CHECK(called("install-agent ovh --agent claude --json"), "choosing an agent asks the CLI for its installer plan");
    see(s, "curl -fsSL https://claude.ai/install.sh");
    capture(s, "09-install-plan");
}

static void install_agent(struct kt_session *s) {
    char expected[512];
    kt_send(s, "y");
    kt_until(s, "Sign in to claude on ovh", 10);
    kt_format(expected, sizeof(expected), "install-agent ovh --agent claude --approve %s\n", install_hash);
    CHECK(called(expected) && flagged("tty-install"), "the approved installer ran in the terminal without --json");
    CHECK(flagged("installed"), "installer completed");
    capture(s, "10-sign-in-handoff");
}

static void sign_in(struct kt_session *s, bool fail_once) {
    kt_send(s, "\r");
    kt_until(s, "FAKE SIGN-IN: open", 6);
    see(s, "Hydra: Sign in to claude"); see(s, "On success you return to Hydra at once");
    capture(s, "11-sign-in-terminal");
    kt_send(s, "\r");
    if (fail_once) {
        kt_until(s, "Press Enter to return to Hydra", 6);
        kt_send(s, "\r");
        kt_until(s, "Sign-in did not finish", 6);
        see(s, "Enter signs in again");
        see(s, "exited with a nonzero status");
        capture(s, "12-sign-in-failed");
        kt_send(s, "\r");
        kt_until(s, "FAKE SIGN-IN: open", 6);
        kt_send(s, "\r");
    }
    kt_until(s, "ovh is ready", 10);
    CHECK(flagged("tty-sign-in") && flagged("signed"), "sign-in ran in the terminal");
    capture(s, "13-done");
}

/* The ready screen puts the project on the host after its plan is approved;
 * declining records that and offers it again. */
static void put_project(struct kt_session *s) {
    char expected[512];
    kt_until(s, "\xe2\x96\x8c Put this project on ovh", 4);
    see(s, "Start a task on ovh"); see(s, "Show ovh in Work"); see(s, "setup steps done");
    kt_send(s, "\r");
    kt_until(s, "Put this repository on ovh", 6);
    CHECK(called("project ovh --from "), "the project's plan is asked for by its repository");
    kt_send(s, "n");
    kt_until(s, "nothing was copied to the host", 6);
    CHECK(called("project ovh --skip --json") && !flagged("placed"), "declining copies nothing and leaves the project out");
    kt_send(s, "\r");
    kt_until(s, "Put this repository on ovh", 6);
    capture(s, "13-project-plan");
    kt_send(s, "y");
    kt_until(s, "with widget on it", 8);
    kt_format(expected, sizeof(expected), "--approve %s --json", project_hash);
    CHECK(called(expected) && flagged("placed"), "approval runs the reviewed plan hash");
    capture(s, "13-project-done");
}

/* A task there: its agents come from the host, the one signed in first. */
static void start_task(struct kt_session *s) {
    kt_until(s, "\xe2\x96\x8c Start a task on ovh", 4);
    kt_send(s, "\r");
    kt_until(s, "New task on ovh", 6);
    see(s, "/home/deploy/widget"); see(s, "claude");
    kt_send(s, "Fix login");
    kt_until(s, "Branch: fix-login", 3);
    see(s, "cursor"); CHECK(!kt_contains(s, "cursor-agent"), "the form offers profiles, not executables");
    capture(s, "13-task-form");
    kt_send(s, "\t\tMake it work\r");
    kt_until(s, "Heads \xc2\xb7 host ovh", 8);
    CHECK(called("fleet init ovh --project /home/deploy/widget -- --profile claude"), "the project is registered on the host");
    CHECK(called("fleet spawn ovh --project /home/deploy/widget -- fix-login --profile claude --prompt Task: Fix login"),
          "the head starts on the host with its agent and objective");
    CHECK(called("Never change the user's checkout at /home/deploy/widget"), "the agent is told about the checkout on the host");
}

static void journey(int cols, int rows, bool fail_once) {
    struct kt_session s;
    const char *flags[] = {"needs_git", fail_once ? "fail_sign_in" : "no_tmux", NULL};
    reset(flags);
    launch(&s, cols, rows);
    add_host(&s);
    trust_key(&s);
    requirements(&s, !fail_once);
    provision(&s);
    install_agent(&s);
    sign_in(&s, fail_once);
    /* Work follows from starting a task or from the last choice; Esc comes back to Hosts. */
    put_project(&s);
    if (fail_once) start_task(&s);
    else kt_send(&s, "jj\r");
    kt_until(&s, "Heads \xc2\xb7 host ovh", 4);
    /* No heads there yet: Work says how to start one, as Hosts does. */
    see(&s, "Start a head"); see(&s, "hydra fleet spawn");
    capture(&s, "14-done-work");
    kt_send(&s, "\033");
    kt_until(&s, "+ Add a host", 4);
    kt_until(&s, "set up", 6);
    capture(&s, "14-hosts-after");
    kt_close(&s, "q", 0, 0);
}

/* A host key that is already known lets the guided run pass preflight on its
 * own; the requirements are still checked and missing tmux still pauses,
 * then Enter shows the plan the guided run returned without rerunning it. */
static void known_key(int cols, int rows) {
    struct kt_session s;
    const char *flags[] = {"known_key", "no_tmux", NULL};
    reset(flags);
    launch(&s, cols, rows);
    add_host(&s);
    kt_until(&s, "Heads cannot run on ovh yet", 6);
    CHECK(called("preflight ovh --json"), "a preflight passed inside the guided run is checked");
    capture(&s, "21-known-key-paused");
    kt_send(&s, "\r");
    kt_until(&s, "Install Hydra on ovh", 6);
    CHECK(calls("setup ovh ") == 1, "continuing shows the kept plan without rerunning setup");
    /* The plan is a modal: its keys are y and n (or Esc); q quits after it. */
    kt_send(&s, "\033");
    kt_until(&s, "Not approved: nothing was changed", 3);
    kt_close(&s, "q", 0, 0);
}

/* No agent can run on the host yet: the agents screen starts on the
 * recommended one (the agent this machine runs, codex in the fixture), says
 * once that installers are reviewed, and Enter there only asks for the
 * installer's plan; Enter on that plan approves nothing. */
static void no_agent(int cols, int rows) {
    struct kt_session s;
    const char *flags[] = {"known_key", "no_agent", NULL};
    reset(flags);
    launch(&s, cols, rows);
    add_host(&s);
    kt_until(&s, "Install Hydra on ovh", 6);
    kt_send(&s, "y");
    kt_until(&s, "Agents on ovh", 8);
    kt_until(&s, "\xe2\x96\x8c Install codex (recommended)", 3);
    capture(&s, "30-agents-none");
    kt_send(&s, "\r");
    kt_until(&s, "esc decline", 8);
    CHECK(called("install-agent ovh --agent codex --json"), "Enter on the recommended agent asks for its installer plan");
    kt_send(&s, "\r");
    kt_pump(&s, 1);
    CHECK(calls("install-agent ") == 1 && !flagged("tty-install"), "Enter on the installer plan approves nothing");
    kt_send(&s, "n");
    kt_until(&s, "Not approved: nothing was changed", 3);
    CHECK(!flagged("tty-install"), "a declined installer never runs");
    kt_close(&s, "q", 0, 0);
}

/* A changed key is refused: no accept action exists, typing yes does nothing
 * and only the read-only check reruns. */
static void changed_key(int cols, int rows) {
    struct kt_session s;
    const char *flags[] = {"changed", NULL};
    reset(flags);
    launch(&s, cols, rows);
    add_host(&s);
    kt_until(&s, "The host key changed", 6);
    kt_pump(&s, .3);
    SOON(&s, !kt_contains(&s, "Type yes") && !kt_contains(&s, "y approve"), "manual recovery only");
    capture(&s, "20-key-changed");
    kt_send(&s, "yes y");
    kt_send(&s, "\r");
    kt_pump(&s, 1);
    kt_until(&s, "The host key changed", 6);
    CHECK(!called("trust-key"), "a changed key is never trusted");
    kt_send(&s, "\033");
    kt_until(&s, "Continue setup", 3);
    kt_close(&s, "q", 0, 0);
}

/* Starts setup from the form with a ~/ SSH config, which reaches the CLI
 * as an absolute path. */
static void add_host_tilde(struct kt_session *s) {
    char config[4096];
    kt_send(s, "3");
    kt_until(s, "+ Add a host", 4);
    kt_send(s, "A");
    kt_until(s, "Hydra connects with your own SSH", 4);
    kt_send(s, "deploy@ovh.example.net\tovh\t~/.ssh/hydra-test");
    kt_until(s, "~/.ssh/hydra-test", 3);
    kt_send(s, "\r");
    kt_until(s, "Checking the host key", 6);
    kt_format(config, sizeof(config), "setup ovh deploy@ovh.example.net --ssh-config %s/.ssh/hydra-test --json", getenv("HOME"));
    /* The notice appears when the step starts; the fake CLI logs its argv a
     * moment later, so wait for the line rather than racing it. */
    for (double end = kt_now() + 6; !called(config) && kt_now() < end;) kt_pump(s, .1);
    CHECK(called(config), "a ~/ SSH config path reaches the CLI as an absolute path");
}

/* Esc during a running step leaves it running; A shows that step again. */
static void escape_keeps_running(struct kt_session *s, long pid) {
    kt_send(s, "\033");
    kt_until(s, "keeps running", 4);
    kt_pump(s, .3);
    CHECK(kill((pid_t)pid, 0) == 0 && !called("setup status ovh --json"), "Esc leaves the running step running");
    kt_send(s, "A");                  /* A while a step runs shows that step */
    kt_until(s, "c cancel step", 4);
}

/* A hanging step shows what runs and for how long, and c stops it: the
 * child is gone and the recorded status is shown instead. Esc leaves it
 * running and gives the list the focus; Enter on its row shows it again. */
static void cancel_running(int cols, int rows, bool escape_first) {
    struct kt_session s;
    const char *flags[] = {"slow_host_key", NULL};
    char path[4096], text[64];
    long pid;
    reset(flags);
    launch(&s, cols, rows);
    add_host_tilde(&s);
    kt_until(&s, "host key\xe2\x80\xa6 2s", 6);
    capture(&s, "30-running");
    kt_format(path, sizeof(path), "%s/slow.pid", state);
    kt_read(path, text, sizeof(text));
    pid = strtol(text, NULL, 10);
    CHECK(pid > 0 && kill((pid_t)pid, 0) == 0, "the slow step is running");
    if (escape_first) escape_keeps_running(&s, pid);
    kt_send(&s, "c");
    kt_until(&s, "Cancelled: Checking the host key", 6);
    see(&s, "\xe2\x96\x8c Continue setup");
    capture(&s, "31-cancelled");
    CHECK(kill((pid_t)pid, 0) != 0, "cancelling stops the step's process");
    CHECK(called("setup status ovh --json"), "after a cancel the recorded status is reread");
    CHECK(!called("trust-key"), "cancelling runs no other step");
    kt_close(&s, "q", 0, 0);
}

/* Hosts: e edits an unfinished setup that has not changed the remote. The
 * same name replaces its record, after its removal plan is approved. */
static void edit_setup(int cols, int rows) {
    struct kt_session s;
    const char *flags[] = {"early", NULL};
    char expected[4096];
    reset(flags);
    launch(&s, cols, rows);
    kt_send(&s, "3");
    kt_until(&s, "Check requirements: blocked", 6);
    kt_send(&s, "j");
    kt_until(&s, "e edit", 3);
    capture(&s, "40-hosts-unfinished");
    kt_send(&s, "e");
    kt_until(&s, "Edit the setup of ovh", 4);
    kt_send(&s, "\t\t~/.ssh/hydra-private");
    kt_until(&s, "~/.ssh/hydra-private", 3);
    capture(&s, "41-edit-form");
    kt_send(&s, "\r");
    kt_until(&s, "Remove the setup record of ovh?", 6);
    see(&s, "Hydra does not");
    CHECK(called("setup remove ovh --json"), "an edit asks the CLI for the removal plan");
    CHECK(!flagged("removed"), "nothing is removed before approval");
    capture(&s, "42-edit-removal-plan");
    kt_send(&s, "y");
    kt_until(&s, "Trust the host key of ovh?", 8);
    kt_format(expected, sizeof(expected), "setup ovh deploy@ovh.example.net --ssh-config %s/.ssh/hydra-private --json", getenv("HOME"));
    CHECK(flagged("removed") && called(expected), "the approved removal restarts setup with the edited SSH config");
    kt_send(&s, "\033");
    kt_until(&s, "Continue setup", 4);
    kt_close(&s, "q", 0, 0);
}

/* Hosts: x removes an unfinished setup's record after its plan; n keeps it. */
static void remove_setup(int cols, int rows) {
    struct kt_session s;
    const char *flags[] = {"early", NULL};
    reset(flags);
    launch(&s, cols, rows);
    kt_send(&s, "3");
    kt_until(&s, "Check requirements: blocked", 6);
    kt_send(&s, "jx");
    kt_until(&s, "Remove the setup record of ovh?", 6);
    capture(&s, "43-remove-plan");
    kt_send(&s, "n");
    kt_until(&s, "Kept the setup record for ovh", 4);
    CHECK(!flagged("removed") && !called("--approve"), "declining keeps the record");
    kt_send(&s, "x");
    kt_until(&s, "Remove the setup record of ovh?", 6);
    kt_send(&s, "y");
    kt_until(&s, "Removed the setup record for ovh", 6);
    CHECK(flagged("removed"), "y removes the record");
    kt_pump(&s, 1);
    SOON(&s, !kt_contains(&s, "Check requirements: blocked"), "the removed setup leaves the Hosts list");
    capture(&s, "44-removed");
    kt_close(&s, "q", 0, 0);
}

/* A new host whose name already has an unfinished setup is caught before
 * anything runs; Enter continues that setup instead. */
static void duplicate_name(int cols, int rows) {
    struct kt_session s;
    const char *flags[] = {"early", NULL};
    reset(flags);
    launch(&s, cols, rows);
    kt_send(&s, "3");
    kt_until(&s, "Check requirements: blocked", 6);
    kt_send(&s, "A");
    kt_until(&s, "Hydra connects with your own SSH", 4);
    kt_send(&s, "deploy@ovh.example.net\tovh\r\r");     /* Enter on the name moves on; Enter on the last field submits */
    kt_until(&s, "ovh already has an unfinished setup", 4);
    CHECK(!called("setup ovh deploy@"), "a duplicate name runs nothing");
    capture(&s, "45-duplicate");
    kt_send(&s, "\r");
    kt_until(&s, "Continue setup", 6);
    CHECK(called("setup status ovh --json"), "Enter continues the existing setup");
    kt_close(&s, "q", 0, 0);
}

int main(void) {
    char fake[4096], path[4096];
    kt_init();
    kt_paths(root, sizeof(root), build, sizeof(build));
    kt_temp(base, sizeof(base), "hydra-remote-setup");
    kt_format(tui, sizeof(tui), "%s/hydra-tui", build);
    kt_format(state, sizeof(state), "%s/state", base);
    kt_format(evidence, sizeof(evidence), "%s/remote-setup-evidence", build);
    kt_mkdir(evidence);
    kt_format(fake, sizeof(fake), "%s/tests/fixtures/tui/setup/fake-hydra-setup.sh", root);
    plan_hash("provision-approval.json", provision_hash, sizeof(provision_hash));
    plan_hash("install-approval.json", install_hash, sizeof(install_hash));
    plan_hash("project-approval.json", project_hash, sizeof(project_hash));
    kt_format(path, sizeof(path), "%s/.git", base);     /* Hydra runs in a checkout: its project is offered */
    kt_mkdir(path);
    setenv("HYDRA_BIN_CMD", fake, 1);
    setenv("HYDRA_SETUP_FAKE", state, 1);
    unsetenv("HYDRA_NONINTERACTIVE");
    journey(140, 40, true);
    journey(80, 24, false);
    changed_key(140, 40);
    changed_key(80, 24);
    known_key(80, 24);
    no_agent(80, 24);
    no_agent(140, 40);
    cancel_running(80, 24, false);
    cancel_running(140, 40, true);
    edit_setup(80, 24);
    remove_setup(140, 40);
    duplicate_name(80, 24);
    kt_remove(base);
    puts("PASS remote setup: add host, typed-yes key trust, blocking requirements, a missing-tmux pause, declined and "
         "approved provision, agent choice (the recommended agent first when none can run), installer and sign-in terminal hand-off (with a failed attempt), done; changed "
         "key refused; known key checked; a hanging step shown with its time, left running by Esc and cancelled by c; an unfinished setup edited, removed (and kept), and a duplicate name caught; 140x40 and 80x24");
    return 0;
}
