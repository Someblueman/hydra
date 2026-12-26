/* User-level input probes. Coordinates are taken from the rendered layout. */
/* --view overview opens Work on the Run page of the active run: its graph,
 * its steps and the selected step's evidence; runs are rows of the list. At
 * 140x40 the list's rows start on row 4 of the terminal: feature-stale is
 * row 5 and the run visualization-proof row 7. */
static void test_visualization(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    struct winsize size;
    setenv("HYDRA_TEST_OVERVIEW", "1", 1);
    result(open_session(&session, tui, hydra, fake_bin, 140, 40) == 0, "open visualization terminal");
    unsetenv("HYDRA_TEST_OVERVIEW");
    (void)wait_for_model(&session);
    result(wait_for_markers(&session, "run visualization-proof   running", "of 4 done", 6000),
           "the overview view name opens the active run's Run page");
    mouse_input(&session, "\033[<0;10;5M");
    result(wait_for_marker(&session, "feature-stale   terminal gone", 1000), "a click selects the head row");
    mouse_input(&session, "\033[<0;110;12M");
    result(wait_for_marker(&session, "Session     terminal gone", 1000) && wait_for_marker(&session, "feature-stale   terminal gone", 300),
           "a click in the side pane focuses it and cannot retarget the list");
    mouse_input(&session, "\033[<0;10;7M");
    result(wait_for_marker(&session, "of 4 done", 1000), "a click on a run row shows its Run page");
    result(wait_for_marker(&session, "Kind       exec, attempt 2", 1000), "the Run page opens on the step that failed");
    write_input(session.master, "\t\tk", 3);
    result(wait_for_marker(&session, "Kind       exec, attempt 1", 1000), "k on the Run page selects a step and shows its evidence");
    write_input(session.master, "j", 1);
    result(wait_for_marker(&session, "Kind       exec, attempt 2", 1000), "the next step's attempts are its own");
    write_input(session.master, "\033j", 2);
    result(wait_for_marker(&session, "run second-run", 1000), "another recorded run is a row of the list");
    write_input(session.master, "k", 1);
    (void)wait_for_marker(&session, "run visualization-proof   running", 1000);
    memset(&size, 0, sizeof(size)); size.ws_col = 40; size.ws_row = 10;
    result(ioctl(session.master, TIOCSWINSZ, &size) == 0, "resize the Run page to a narrow terminal");
    write_input(session.master, "\t", 1);
    result(wait_for_marker(&session, "of 4 done", 1000), "one pane at a time: Tab shows the run's steps at 40x10");
    size.ws_col = 140; size.ws_row = 40;
    (void)ioctl(session.master, TIOCSWINSZ, &size);
    result(wait_for_marker(&session, "Kind       exec, attempt 2", 1000), "the selected step is kept after resize");
    write_input(session.master, "\t\r", 2);
    result(wait_for_marker(&session, "Step tests runs on no head of its own", 1000) && still_running(&session),
           "Enter on a step without a head says there is no conversation to open");
    write_input(session.master, "q", 1);
    result(wait_for_exit(&session) == 0, "visualization exits normally");
    result(terminal_restored(&session), "visualization preserves exact terminal settings");
    close_session(&session);
}

/* At 80x20 the selected step's summary is taller than the rows the Run
 * page leaves under its steps: the evidence rule says so, and PgDn on the
 * focused page brings the rest into view, its Next row whole; PgUp goes
 * back to the top. */
static void test_visualization_short(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    setenv("HYDRA_TEST_OVERVIEW", "1", 1);
    result(open_session(&session, tui, hydra, fake_bin, 80, 20) == 0, "open short visualization terminal");
    unsetenv("HYDRA_TEST_OVERVIEW");
    (void)wait_for_model(&session);
    result(wait_for_markers(&session, "of 4 done", "pgdn more", 6000), "a step summary taller than the Run page says PgDn shows more");
    write_input(session.master, "\t", 1);
    (void)wait_for_marker(&session, "step", 1000);
    write_input(session.master, "\033[6~\033[6~\033[6~\033[6~", 16);
    result(wait_for_marker(&session, "Needed by  review", 1000) && !session_visible(&session, "pgdn more"),
           "PgDn on the Run page shows the rest of the step summary");
    write_input(session.master, "\033[5~\033[5~\033[5~\033[5~", 16);
    result(wait_for_marker(&session, "Next       Running step build", 1000), "PgUp goes back to the top of the summary");
    write_input(session.master, "q", 1);
    result(wait_for_exit(&session) == 0, "short visualization exits normally");
    close_session(&session);
}

/* The launcher's exit record reaches Details through the head row (its last
 * field, native-agent-exit.tsv) with no launcher line left on the screen:
 * later output scrolled it away. */
static void details_exit_recorded(const char *tui, const char *hydra, const char *fake_bin, const char *capture) {
    struct session session;
    char heads[4096];
    fixture_path(heads, sizeof(heads), "native-agent-exit.tsv");
    unlink(capture);
    result(write_marker_file(capture, "$ codex login\nOpening the browser to sign in.\n$ \n"),
           "write pane text that no longer shows the launcher's line");
    setenv("FAKE_TMUX_CAPTURE", capture, 1);
    setenv("HYDRA_TUI_FIXTURE", heads, 1);
    result(open_session(&session, tui, hydra, fake_bin, 140, 40) == 0, "open the recorded-exit terminal");
    unsetenv("FAKE_TMUX_CAPTURE");
    unsetenv("HYDRA_TUI_FIXTURE");
    (void)wait_for_model(&session);
    result(wait_for_marker(&session, "Opening the browser", 6000) && wait_for_marker(&session, "agent exited (status 1);", 1000) &&
           !session_visible(&session, "Hydra: codex exited") && !session_visible(&session, "(the live terminal)"),
           "with no launcher line on screen the recorded exit still says the agent exited");
    write_input(session.master, "q", 1);
    result(wait_for_exit(&session) == 0, "the recorded-exit terminal exits normally");
    close_session(&session);
}

/* When the agent leaves its terminal, Hydra's launcher records it beside
 * the head and says so in the terminal, and the pane becomes a shell; the
 * head's Details then report that, not a running agent in "the live
 * terminal". A head row without the record falls back to the line. */
static void test_details_agent_exited(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char capture[] = "/tmp/hydra-exited-capture.XXXXXX";
    int fd = mkstemp(capture);
    result(fd >= 0, "create the pane text of an agent that exited");
    if (fd < 0) return;
    close(fd); unlink(capture);
    result(write_marker_file(capture, "Not logged in. Run: codex login\n"
                             "Hydra: codex exited with status 1; this pane is now a shell for head feature-live.\n$ \n"),
           "write the pane text of an agent that exited");
    setenv("FAKE_TMUX_CAPTURE", capture, 1);
    result(open_session(&session, tui, hydra, fake_bin, 140, 40) == 0, "open the exited-agent terminal");
    unsetenv("FAKE_TMUX_CAPTURE");
    (void)wait_for_model(&session);
    result(wait_for_marker(&session, "agent exited (status 1);", 6000) && !session_visible(&session, "(the live terminal)"),
           "Details say the agent exited and the terminal is a shell, not that it is running");
    write_input(session.master, "q", 1);
    result(wait_for_exit(&session) == 0, "the exited-agent terminal exits normally");
    close_session(&session);
    details_exit_recorded(tui, hydra, fake_bin, capture);
    unlink(capture);
}

static void test_visualization_refresh(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char marker[] = "/tmp/hydra-viz-refresh.XXXXXX";
    int fd = mkstemp(marker), i;
    result(fd >= 0, "create owned refresh-failure marker");
    if (fd < 0) return;
    close(fd); unlink(marker);
    setenv("HYDRA_TEST_TUI_HANG_FILE", marker, 1);
    setenv("HYDRA_TEST_OVERVIEW", "1", 1);
    result(open_session(&session, tui, hydra, fake_bin, 140, 40) == 0, "open refresh visualization terminal");
    unsetenv("HYDRA_TEST_TUI_HANG_FILE"); unsetenv("HYDRA_TEST_OVERVIEW");
    (void)wait_for_marker(&session, "of 4 done", 1000);
    /* While the marker exists the CLI does not answer the snapshot's question,
     * and the refresh runs out of its time (ten seconds). */
    fd = open(marker, O_WRONLY | O_CREAT | O_EXCL, 0600);
    result(fd >= 0, "inject a failed subsequent observation");
    if (fd >= 0) close(fd);
    /* Input activity must not indefinitely postpone refresh. */
    for (i = 0; i < 160 && !session_visible(&session, "state read timed out; showing last good snapshot"); i++) {
        write_input(session.master, "j", 1);
        (void)wait_for_marker(&session, "state read timed out; showing last good snapshot", 100);
    }
    result(session_visible(&session, "state read timed out; showing last good snapshot"),
           "continuous input still refreshes and labels the retained snapshot");
    unlink(marker);
    result(wait_for_marker(&session, "\xe2\x97\x8f live", 4000), "successful observation clears stale state");
    write_input(session.master, "q", 1);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "refresh recovery preserves terminal state");
    close_session(&session);
}

static void test_visualization_hosts(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    setenv("HYDRA_TEST_FLEET_VIEW", "1", 1);
    result(open_session(&session, tui, hydra, fake_bin, 140, 40) == 0, "open host visualization terminal");
    unsetenv("HYDRA_TEST_FLEET_VIEW");
    result(wait_for_marker(&session, "CPU / memory / load: unavailable", 1000), "host detail distinguishes missing telemetry");
    write_input(session.master, "j\r", 2);
    result(wait_for_marker(&session, "Showing host empty", 1000), "Enter follows an empty host's work, filtered to that host");
    result(wait_for_marker(&session, "No work on this host yet", 1000) && session_visible(&session, "hydra fleet spawn empty") &&
           !session_visible(&session, "feature-build"), "empty host does not borrow another host's head and says how to start one");
    write_input(session.master, "\033", 1);
    result(wait_for_marker(&session, "List response: responded", 2000), "Esc returns to Hosts from the host's work");
    write_input(session.master, "3", 1);
    result(wait_for_marker(&session, "Observed 3", 2000), "Hosts lists the observed hosts again");
    mouse_input(&session, "\033[<0;10;7M");
    result(wait_for_marker(&session, "List response: failed", 1000), "mouse selects failed host and its response details");
    write_input(session.master, "q", 1);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "host view restores terminal settings");
    close_session(&session);
}
