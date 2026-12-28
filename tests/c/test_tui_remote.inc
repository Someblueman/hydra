/* One workspace across local and remote execution (U11): a local and a
 * remote observation side by side, the location filter, acting on a remote
 * item through the public CLI with exact argv, a stale and a disconnected
 * remote observation, and 80x24 / 140x40 fits. The fake hydra answers
 * `tui --remote-data` with a fixture and can lose or change it on request. */
static void remote_env_clear(void) {
    (void)unsetenv("HYDRA_TEST_REMOTE_FIXTURE"); (void)unsetenv("HYDRA_TEST_REMOTE_FAIL_FILE");
    (void)unsetenv("HYDRA_TEST_REMOTE_SWITCH_FILE"); (void)unsetenv("HYDRA_TEST_ATTACH_ARGV");
    (void)unsetenv("HYDRA_TEST_TASK_ARGV"); (void)unsetenv("HYDRA_TEST_CANCEL_ARGV");
}

/* Local heads and a remote head and task in one list; L cycles the location. */
static void test_remote_side_by_side(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char fixture[4096];
    fixture_path(fixture, sizeof(fixture), "remote-v3.tsv");
    (void)setenv("HYDRA_TEST_REMOTE_FIXTURE", fixture, 1);
    if (!result(open_session(&session, tui, hydra, fake_bin, 140, 40) == 0, "open unified workspace terminal")) { remote_env_clear(); return; }
    (void)wait_for_raw(&session);
    (void)wait_for_model(&session);
    result(wait_for_marker(&session, "builder/feature-", 6000), "a remote head is listed beside local heads");
    result(wait_for_marker(&session, "task_build", 2000), "a remote task is listed beside local heads");
    result(wait_for_marker(&session, "local   ", 1000), "the list names where each row runs at 140 columns");
    result(wait_for_marker(&session, "Remote live", 3000), "the footer reports the remote observation beside the local one");
    write_input(session.master, "L", 1U);
    result(wait_for_marker(&session, "Showing local work", 1000), "L narrows to local work");
    write_input(session.master, "L", 1U);
    result(wait_for_marker(&session, "Showing remote work", 1000), "L narrows to remote work");
    write_input(session.master, "L", 1U);
    result(wait_for_marker(&session, "Showing host builder", 1000), "L narrows to one host");
    result(wait_for_marker(&session, "Heads   host builder", 1000), "the list's rule names the host filter");
    write_input(session.master, "\033", 1U);
    result(wait_for_marker(&session, "Showing all work", 1000), "Esc shows all work again");
    {
        struct winsize size;
        memset(&size, 0, sizeof(size)); size.ws_col = 80; size.ws_row = 24;
        result(ioctl(session.master, TIOCSWINSZ, &size) == 0, "resize the unified list to 80x24");
    }
    write_input(session.master, "t", 1U);
    result(wait_for_screen_text(&session, "builder/feature-", 80, 24, 3000), "the unified list fits 80x24");
    write_input(session.master, "t", 1U);
    if (!result(wait_for_screen_text(&session, "q quit", 80, 24, 3000), "hints stay visible at 80x24")) session_dump(&session);
    write_input(session.master, "2", 1U);
    result(wait_for_markers(&session, "Needs you", "Approve S-1: T-1", 6000), "Inbox reads the one local-and-remote stream");
    write_input(session.master, "\033", 1U);
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "unified workspace exits and restores the terminal");
    close_session(&session);
    remote_env_clear();
}

/* The Work list with the remote head selected. The local heads come from
 * their own observation, and when it answers after the remote one the
 * selection goes back to the first local head, so the keys that count down
 * to the remote head wait until both are listed (a slow machine, or
 * HYDRA_TEST_TUI_DELAY, makes the local one late). */
static bool select_remote_head(struct session *session) {
    write_input(session->master, "1", 1U);
    (void)wait_for_marker(session, "Heads  ", 6000);
    if (!wait_for_markers(session, "builder/feature-", "feature-unavailable", 15000)) return false;
    write_input(session->master, "jjj", 3U);
    return wait_for_marker(session, "on builder   desired", 10000);
}

/* The dispatch notice is replaced by the control's completion notice as soon
 * as the detached child is reaped; a fast child can finish before a frame
 * shows the first one, so either notice proves this dispatch. */
static bool wait_for_dispatch(struct session *session, const char *dispatched, const char *finished, long timeout_ms) {
    long long deadline = monotonic_ms() + timeout_ms;
    do {
        if (wait_for_marker(session, dispatched, 50) || wait_for_marker(session, finished, 50)) return true;
    } while (monotonic_ms() < deadline);
    return false;
}

/* Acting on remote work: attach through fleet attach, interrupt through
 * fleet cancel and a task decision through fleet task, each with the exact
 * host, project, instance and task identity. */
static void test_remote_actions(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char fixture[4096], attach_path[128], cancel_path[128], task_path[128], captured[1024];
    fixture_path(fixture, sizeof(fixture), "remote-v3.tsv");
    snprintf(attach_path, sizeof(attach_path), "/tmp/hydra-u11-attach-%ld", (long)getpid());
    snprintf(cancel_path, sizeof(cancel_path), "/tmp/hydra-u11-cancel-%ld", (long)getpid());
    snprintf(task_path, sizeof(task_path), "/tmp/hydra-u11-task-%ld", (long)getpid());
    (void)unlink(attach_path); (void)unlink(cancel_path); (void)unlink(task_path);
    (void)setenv("HYDRA_TEST_REMOTE_FIXTURE", fixture, 1);
    (void)setenv("HYDRA_TEST_ATTACH_ARGV", attach_path, 1);
    (void)setenv("HYDRA_TEST_CANCEL_ARGV", cancel_path, 1);
    (void)setenv("HYDRA_TEST_TASK_ARGV", task_path, 1);
    if (!result(open_session(&session, tui, hydra, fake_bin, 100, 30) == 0, "open remote action terminal")) { remote_env_clear(); return; }
    (void)wait_for_raw(&session);
    (void)wait_for_model(&session);
    result(wait_for_marker(&session, "task_build", 6000), "remote rows are present before acting");
    /* The Work list (the control centre opens on the Workspace, whose tree
     * also lists runs): local heads, then the remote head. */
    result(select_remote_head(&session), "the remote head's conversation header names its host");
    write_input(session.master, "x", 1U);
    result(wait_for_marker(&session, "Interrupt feature-build on builder?", 2000), "x on a remote head asks to interrupt, naming host and branch");
    write_input(session.master, "y", 1U);
    result(wait_for_marker(&session, "Interrupt sent to the remote head", 4000), "a confirmed interrupt runs fleet cancel");
    result(read_small_file(cancel_path, captured, sizeof(captured)) &&
           strstr(captured, "fleet\ncancel\nbuilder\n--project\n/work/project\n--instance\ninstance_aaaaaaaaaaaaaaaaaaaa\n--\nfeature-build\n") != NULL,
           "interrupt carries the exact host, project, instance and branch");
    write_input(session.master, "jj", 2U);
    result(wait_for_marker(&session, "owner recorded", 2000), "the task row can be selected after the heads");
    write_input(session.master, "Y", 1U);
    result(wait_for_markers(&session, "Approve task task_build on builder?", "esc", 2000), "Y on a remote task asks to confirm, naming the task and host");
    write_input(session.master, "y", 1U);
    result(wait_for_dispatch(&session, "approve dispatched for task_build", "dispatch finished; outcome unconfirmed / refresh task evidence: task:approve task_build", 4000),
           "a confirmed decision is dispatched");
    sleep_ms(500);
    result(read_small_file(task_path, captured, sizeof(captured)) &&
           strstr(captured, "fleet\ntask\ndecide\nbuilder\n--id\ntask_build\n--request\nreq-1\n--decision\napprove\n--trust-spec\n0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n") != NULL,
           "the decision carries the exact task, request and bound spec");
    write_input(session.master, "kk", 2U);
    (void)wait_for_marker(&session, "on builder   desired", 2000);
    write_input(session.master, "a", 1U);
    result(wait_for_screen_text(&session, "FAKE REMOTE ATTACH", 100, 30, 4000), "a on a remote head attaches through fleet attach in the workspace");
    result(read_small_file(attach_path, captured, sizeof(captured)) &&
           strstr(captured, "fleet\nattach\nbuilder\n--project\n/work/project\n--instance\ninstance_aaaaaaaaaaaaaaaaaaaa\n--\nfeature-build\n") != NULL,
           "attach carries the exact host, project, instance and branch");
    write_input(session.master, "\035", 1U);
    result(wait_for_marker(&session, "Keys go to Hydra", 2000), "Ctrl-] leaves remote input the same way as local input");
    write_input(session.master, "\034q", 2U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "remote action terminal exits and restores the terminal");
    close_session(&session);
    (void)unlink(attach_path); (void)unlink(cancel_path); (void)unlink(task_path);
    remote_env_clear();
}

/* A lost remote observation is STALE with its age, refuses actions and keeps
 * the rows; a host that stops answering keeps its rows as the last
 * observation, disconnected, until r and a fresh observation bring it back. */
static bool copy_file(const char *from, const char *to) {
    char bytes[8192];
    FILE *in = fopen(from, "r"), *out = in ? fopen(to, "w") : NULL;
    size_t length;
    if (!in || !out) { if (in) fclose(in); return false; }
    while ((length = fread(bytes, 1U, sizeof(bytes), in)) > 0) (void)fwrite(bytes, 1U, length, out);
    fclose(in);
    return fclose(out) == 0;
}

static void test_remote_stale_and_disconnected(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char fixture[4096], switched[4096], fail_path[128], attach_path[128], switch_path[128];
    int fd;
    fixture_path(fixture, sizeof(fixture), "remote-v3.tsv");
    fixture_path(switched, sizeof(switched), "remote-v3-disconnected.tsv");
    snprintf(fail_path, sizeof(fail_path), "/tmp/hydra-u11-fail-%ld", (long)getpid());
    snprintf(attach_path, sizeof(attach_path), "/tmp/hydra-u11-stale-attach-%ld", (long)getpid());
    snprintf(switch_path, sizeof(switch_path), "/tmp/hydra-u11-switch-%ld", (long)getpid());
    (void)unlink(fail_path); (void)unlink(attach_path); (void)unlink(switch_path);
    (void)setenv("HYDRA_TEST_REMOTE_FIXTURE", fixture, 1);
    (void)setenv("HYDRA_TEST_REMOTE_FAIL_FILE", fail_path, 1);
    (void)setenv("HYDRA_TEST_REMOTE_SWITCH_FILE", switch_path, 1);
    (void)setenv("HYDRA_TEST_ATTACH_ARGV", attach_path, 1);
    if (!result(open_session(&session, tui, hydra, fake_bin, 100, 30) == 0, "open stale remote terminal")) { remote_env_clear(); return; }
    (void)wait_for_raw(&session);
    (void)wait_for_model(&session);
    result(wait_for_marker(&session, "builder/feature-", 6000), "remote rows arrive");
    result(select_remote_head(&session), "the remote head is selected once the local heads are listed");
    fd = open(fail_path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    result(fd >= 0, "inject a lost remote observation");
    if (fd >= 0) close(fd);
    result(wait_for_marker(&session, "Remote: STALE, last good observation", 12000), "a lost remote observation is STALE with the age of the last good one");
    if (!result(wait_for_marker(&session, "observation stale, last good observation", 3000), "the remote head's status is stale, not its desired state")) session_dump(&session);
    write_input(session.master, "a", 1U);
    result(wait_for_marker(&session, "Remote target is stale", 3000), "a stale observation refuses to attach");
    result(access(attach_path, F_OK) != 0, "a stale observation never invokes fleet attach");
    write_input(session.master, "x", 1U);
    result(wait_for_marker(&session, "Remote target is stale", 3000), "a stale observation refuses to interrupt");
    (void)unlink(fail_path);
    result(copy_file(switched, switch_path), "switch the host to one that stops answering");
    write_input(session.master, "r", 1U);
    result(wait_for_marker(&session, "Reconnecting to builder", 2000), "r asks for a fresh observation of the host");
    if (!result(wait_for_marker(&session, "retained from an observation", 12000), "a host that stops answering keeps its head as a retained row with its age")) session_dump(&session);
    result(wait_for_marker(&session, "disconnected   on builder", 2000), "the retained row says its host is disconnected");
    write_input(session.master, "a", 1U);
    result(wait_for_marker(&session, "host builder is disconnected", 3000), "a disconnected host refuses to attach");
    result(access(attach_path, F_OK) != 0, "a disconnected host never invokes fleet attach");
    write_input(session.master, "3", 1U);
    result(wait_for_marker(&session, "disconnected", 2000), "Hosts shows the host as disconnected");
    result(wait_for_marker(&session, "retained row", 2000), "Hosts counts the retained rows");
    (void)unlink(switch_path);
    write_input(session.master, "jr", 2U);
    result(wait_for_marker(&session, "Reconnecting to builder", 2000), "r on a host row retries that host");
    if (!result(wait_for_marker(&session, " is connected", 12000), "a host that answers again is connected with a fresh observation")) session_dump(&session);
    /* A host that is off as the fleet helper reports it: its tasks come from
     * the helper's record, its heads only from what was shown before. */
    fixture_path(switched, sizeof(switched), "remote-v3-unreachable.tsv");
    result(copy_file(switched, switch_path), "switch the host off");
    write_input(session.master, "r", 1U);
    if (!result(wait_for_markers(&session, "does not answer", "last seen 45s ago", 12000), "a host that is off says so, with the age of its data")) session_dump(&session);
    write_input(session.master, "1", 1U);
    if (!result(wait_for_marker(&session, "builder/feature-", 3000), "a host that is off keeps its heads in the list")) session_dump(&session);
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "stale remote terminal exits and restores the terminal");
    close_session(&session);
    (void)unlink(fail_path); (void)unlink(attach_path); (void)unlink(switch_path);
    remote_env_clear();
}

/* What a remote agent asks is listed only while its host is observed. */
static void test_remote_waiting_stale(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char fixture[4096], fail_path[128];
    int fd;
    fixture_path(fixture, sizeof(fixture), "remote-v3-waiting.tsv");
    snprintf(fail_path, sizeof(fail_path), "/tmp/hydra-remote-waiting-%ld", (long)getpid());
    (void)unlink(fail_path);
    (void)setenv("HYDRA_TEST_REMOTE_FIXTURE", fixture, 1);
    (void)setenv("HYDRA_TEST_REMOTE_FAIL_FILE", fail_path, 1);
    if (!result(open_session(&session, tui, hydra, fake_bin, 140, 30) == 0, "open the remote waiting terminal")) { remote_env_clear(); return; }
    (void)wait_for_raw(&session);
    (void)wait_for_model(&session);
    result(wait_for_marker(&session, "needs you", 6000), "Work says that the remote head needs the user");
    write_input(session.master, "2", 1U);
    result(wait_for_marker(&session, "Needs permission: builder/feature-build", 6000), "Inbox lists the remote agent that asks");
    fd = open(fail_path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    result(fd >= 0, "lose the remote observation");
    if (fd >= 0) close(fd);
    if (!result(screen_loses(&session, "Needs permission: builder/feature-build", 15000), "a question from a stale observation is not listed as current")) session_dump(&session);
    (void)unlink(fail_path);
    result(wait_for_marker(&session, "Needs permission: builder/feature-build", 15000), "and is listed again once the host answers");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "the remote waiting terminal restores");
    close_session(&session);
    (void)unlink(fail_path);
    remote_env_clear();
}

#define REMOTE_WAIT "instance_aaaaaaaaaaaaaaaaaaaa:1788786009:-/Bash/7"
#define REMOTE_REPLY "fleet\nreply\nbuilder\n--project\n/work/project\n--timeout\n20\n--\nfeature-build\n--wait\n" REMOTE_WAIT "\n"

static bool write_text(const char *path, const char *text) {
    FILE *file = fopen(path, "w");
    if (!file) return false;
    fputs(text, file);
    return fclose(file) == 0;
}

/* An agent on another host is answered from Inbox: the request is read from
 * its host, and the answer names exactly the wait that was read. */
static void test_remote_reply(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char fixture[4096], base[96], request[128], id[128], argv_path[128], failure[128];
    fixture_path(fixture, sizeof(fixture), "remote-v3-waiting.tsv");
    snprintf(base, sizeof(base), "/tmp/hydra-remote-reply-%ld", (long)getpid());
    snprintf(request, sizeof(request), "%s", base); snprintf(id, sizeof(id), "%s.id", base);
    snprintf(argv_path, sizeof(argv_path), "%s.argv", base); snprintf(failure, sizeof(failure), "%s.failure", base);
    (void)unlink(argv_path);
    result(write_text(id, REMOTE_WAIT "\n") &&
           write_text(request, "{\"ok\":true,\"command\":\"reply\",\"data\":{\"id\":\"" REMOTE_WAIT "\",\"kind\":\"permission\","
                      "\"reply\":\"decision\",\"text\":\"command: make install\\n  --prefix \\/opt\",\"questions\":[]}}\n") &&
           write_text(failure, "{\"ok\":false,\"command\":\"fleet\",\"error\":{\"code\":\"outcome_unknown\",\"message\":\"connection lost\"}}\n"),
           "the host has a request");
    (void)setenv("HYDRA_TEST_REMOTE_FIXTURE", fixture, 1);
    (void)setenv("HYDRA_TEST_REPLY_ARGV", argv_path, 1);
    (void)setenv("HYDRA_TEST_REPLY_REQUEST", request, 1);
    (void)setenv("HYDRA_TEST_REPLY_FAILURE", failure, 1);
    if (!result(open_session(&session, tui, hydra, fake_bin, 120, 36) == 0, "open the remote reply terminal")) goto cleanup;
    (void)wait_for_raw(&session);
    (void)wait_for_model(&session);
    (void)wait_for_marker(&session, "needs you", 6000);
    write_input(session.master, "2", 1U);
    if (!result(wait_for_markers(&session, "Needs permission: builder/feature-build", "enter reads all of it", 6000), "Inbox says how to read a remote request")) session_dump(&session);
    write_input(session.master, "Y", 1U);
    if (!result(wait_for_markers(&session, "Allow this once", "--prefix /opt", 4000), "Y shows the whole request of the remote agent")) session_dump(&session);
    write_input(session.master, "y", 1U);
    result(inbox_argv(&session, argv_path, REMOTE_REPLY "--allow\n", 4000), "y allows exactly that request on its host");
    unlink(argv_path);
    result(wait_for_marker(&session, "Allow sent: builder/feature-build", 4000), "and says so");
    write_input(session.master, "N", 1U);
    result(wait_for_marker(&session, "What to do instead", 3000), "N offers to say why");
    write_input(session.master, "use make check\r", 15U);
    result(inbox_argv(&session, argv_path, REMOTE_REPLY "--deny\n--\nuse make check\n", 4000), "a refusal carries its reason to the host");
    unlink(argv_path);
    if (!result(wait_for_markers(&session, "It is not known whether", "connection lost (outcome_unknown)", 4000), "a lost connection is not called undelivered")) session_dump(&session);
    write_input(session.master, "\033", 1U);
    result(write_text(id, "another wait\n"), "the agent goes on");
    sleep_ms(300);
    write_input(session.master, "Y", 1U);
    if (!result(wait_for_markers(&session, "Could not read what the agent", "wait_ended", 4000) && !marker_file_exists(argv_path), "a request that is gone cannot be answered")) session_dump(&session);
    write_input(session.master, "\033", 1U);
    sleep_ms(300);
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "the remote reply terminal restores");
    close_session(&session);
cleanup:
    (void)unlink(request); (void)unlink(id); (void)unlink(argv_path); (void)unlink(failure);
    (void)unsetenv("HYDRA_TEST_REPLY_ARGV"); (void)unsetenv("HYDRA_TEST_REPLY_REQUEST"); (void)unsetenv("HYDRA_TEST_REPLY_FAILURE");
    remote_env_clear();
}

/* Remote decision requests in Inbox: an approval on a host is a Decisions
 * item naming that host; Y on a fresh observation confirms and decides it
 * through the host's receiver with the exact task, request and spec; on a
 * host whose observation is not fresh it is refused with the reason. */
static void test_inbox_remote_decision(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char fixture[4096], attention[128], task_path[128], captured[1024];
    FILE *file;
    fixture_path(fixture, sizeof(fixture), "remote-v3.tsv");
    snprintf(attention, sizeof(attention), "/tmp/hydra-u11-attention-%ld", (long)getpid());
    snprintf(task_path, sizeof(task_path), "/tmp/hydra-u11-inbox-task-%ld", (long)getpid());
    (void)unlink(task_path);
    file = fopen(attention, "w");
    if (!result(file != NULL, "remote attention fixture writes")) return;
    fputs("HYDRA_ATTENTION\t3\n"
          "ITEM\tfleet overview\tapproval\tapproval_pending\t/work/project\tbuilder\ttask_build\trun_1\timplement\tattempt-1\thead_r\tinstance_r\treq-1\t-\t1111111111111111111111111111111111111111111111111111111111111111\taaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\tfresh\ttask-observe\t1\tbuild-plan\t-\n"
          "ITEM\tfleet overview\tapproval\tapproval_pending\t/srv/archive\tarchive\ttask_index\trun_2\tindex\tattempt-1\thead_s\tinstance_s\treq-2\t-\t2222222222222222222222222222222222222222222222222222222222222222\tbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\tfresh\ttask-observe\t1\tindex-plan\t-\n"
          "END\t2\t0\t0\n", file);
    fclose(file);
    (void)setenv("HYDRA_TEST_REMOTE_FIXTURE", fixture, 1);
    (void)setenv("HYDRA_TEST_TASK_ARGV", task_path, 1);
    (void)setenv("HYDRA_ATTENTION_FIXTURE", attention, 1);
    if (!result(open_session(&session, tui, hydra, fake_bin, 120, 30) == 0, "open remote Inbox terminal")) goto cleanup;
    (void)wait_for_raw(&session);
    (void)wait_for_model(&session);
    result(wait_for_marker(&session, "task_build", 6000), "the remote observation arrives before deciding");
    write_input(session.master, "2", 1U);
    result(wait_for_markers(&session, "Approve implement: build-plan", "on builder", 4000), "a remote approval is a decision naming its host");
    /* The selected item's Summary sits beside the list and names its host. */
    result(wait_for_marker(&session, "Host        builder", 2000), "the first remote approval is selected");
    write_input(session.master, "Y", 1U);
    result(wait_for_markers(&session, "Approve implement on builder?", "Task task_build", 2000), "Y asks to approve, naming the host, task and request");
    write_input(session.master, "y", 1U);
    result(wait_for_dispatch(&session, "approve dispatched for task_build", "task:approve task_build", 4000), "a confirmed remote decision is dispatched");
    sleep_ms(500);
    result(read_small_file(task_path, captured, sizeof(captured)) &&
           strstr(captured, "fleet\ntask\ndecide\nbuilder\n--id\ntask_build\n--request\nreq-1\n--decision\napprove\n--trust-spec\n0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n") != NULL,
           "the Inbox decision carries the exact task, request and bound spec");
    (void)unlink(task_path);
    write_input(session.master, "j", 1U);
    result(wait_for_marker(&session, "Host        archive", 2000), "the second remote approval can be selected");
    write_input(session.master, "Y", 1U);
    result(wait_for_marker(&session, "Not decided on archive", 2000), "a request whose host is not freshly observed is refused with the reason");
    sleep_ms(300);
    result(!marker_file_exists(task_path), "a refused remote decision sends nothing");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "remote Inbox terminal restores");
    close_session(&session);
cleanup:
    (void)unlink(attention); (void)unlink(task_path); (void)unsetenv("HYDRA_ATTENTION_FIXTURE");
    remote_env_clear();
}
