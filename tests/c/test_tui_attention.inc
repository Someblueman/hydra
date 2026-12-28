/* Inbox over the attention read: approvals, results and items Hydra cannot
 * classify are listed with the head snapshot's gates, stopped terminals and
 * recovery findings (the store of native-v2.tsv: two heads with a pending
 * gate each, two stopped terminals with their dead sessions folded in, and
 * two repairs, a leftover lock and a leftover worktree). */
static void test_attention(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    if (!result(open_session(&session, tui, hydra, fake_bin, 100, 30) == 0, "open attention terminal")) return;
    result(wait_for_raw(&session), "attention terminal enters raw mode");
    (void)wait_for_model(&session);
    write_input(session.master, "2", 1U);
    result(wait_for_markers(&session, "Decisions 3", "Ready for review 1", 3000),
           "2 opens Inbox, which lists the approval with the gates and the result to review");
    result(wait_for_marker(&session, "Approve S-1: T-1", 1000), "Inbox rows read as sentences");
    result(wait_for_marker(&session, "step S-1   new", 1000), "a new item says so");
    result(wait_for_markers(&session, "Agents 2", "Repairs 3", 1000), "stopped terminals and repairs are listed after decisions");
    write_input(session.master, "AB", 2U);
    sleep_ms(150);
    write_input(session.master, "[", 1U);
    result(wait_for_markers(&session, "Route       workflow-request", "navigable", 1000),
           "letters A and B do not move the selection; [ opens the first item's Technical page");
    write_input(session.master, "]", 1U);
    result(wait_for_marker(&session, "Review the evidence", 1000), "] returns to the Summary with the item's keys");
    write_input(session.master, "s", 1U);
    result(wait_for_marker(&session, "Marked seen", 1000), "marking seen gives visible feedback");
    result(wait_for_marker(&session, "Seen, but still needs your decision", 1000), "a seen approval still needs a decision");
    result(wait_for_marker(&session, "Decisions 3", 1000), "a seen approval stays in Decisions");
    result(still_running(&session), "marking seen is read-only and keeps TUI alive");
    write_input(session.master, "\t", 1U);
    sleep_ms(100);
    write_input(session.master, "\033", 1U);
    sleep_ms(100);
    write_input(session.master, "\033", 1U);
    sleep_ms(150);
    /* Inbox was opened as a screen (2), not a jump: Esc never leaves it. */
    result(wait_for_marker(&session, "Decisions 3", 1000) && !wait_for_marker(&session, "Heads  ", 300),
           "Esc leaves the detail and then stays on Inbox, which was not a jump");
    write_input(session.master, "1", 1U);
    result(wait_for_marker(&session, "Heads  ", 1000), "1 then opens Work");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "attention exits with terminal restored");
    close_session(&session);
}

static bool attention_paths(char *path, size_t path_size, char *fail, size_t fail_size) {
    return snprintf(path, path_size, "/tmp/hydra-attention-pty-%ld.tsv", (long)getpid()) >= (int)path_size ||
        snprintf(fail, fail_size, "/tmp/hydra-attention-fail-%ld", (long)getpid()) >= (int)fail_size;
}
static bool write_attention_fixture(const char *path, const char *contents) {
    char temporary[320]; FILE *file; int written;
    written = snprintf(temporary, sizeof(temporary), "%s.tmp.%ld", path, (long)getpid());
    if (written < 0 || (size_t)written >= sizeof(temporary)) return false;
    file = fopen(temporary, "w");
    if (!file) return false;
    if (fputs(contents, file) == EOF || fclose(file) != 0) { unlink(temporary); return false; }
    if (rename(temporary, path) != 0) { unlink(temporary); return false; }
    return true;
}
/* ctrl+r reads everything again, attention included. */
static void attention_refresh(struct session *session) { session_drain(session); write_input(session->master, "\022", 1U); }
static void attention_expect_stale(struct session *session, const char *path, const char *contents, const char *label) {
    const char *good = "HYDRA_ATTENTION\t1\nITEM\tworkflow\tapproval\tknown-good\t/project\tlocal\tGOOD\tR\tS\t1\thead\tinstance\trequest\tbinding\t1111111111111111111111111111111111111111111111111111111111111111\t9999999999999999999999999999999999999999999999999999999999999999\tfresh\tworkflow-request\t1\nEND\t1\t0\t0\n";
    (void)write_attention_fixture(path, good); attention_refresh(session);
    if (!result(wait_for_markers(session, "Decisions 3", "Approve S: GOOD", 3000), "valid snapshot accepted before negative case")) return;
    if (!write_attention_fixture(path, contents)) { result(false, label); return; }
    attention_refresh(session);
    result(wait_for_markers(session, "reading it failed", "Approve S: GOOD", 3000), label);
}
static bool write_attention_many_item(FILE *file, size_t i, bool unique) {
    char line[512]; int written;
    written = snprintf(line, sizeof(line), "ITEM\tworkflow\tapproval\tcap\t/project\tlocal\tT-%zu\tR\tS\t1\thead\tinstance\trequest\tbinding\t%064zx\t%064zx\tfresh\tworkflow-request\t1\n", unique ? i : 0U, unique ? i + 1U : 1U, unique ? i + 1001U : 1U);
    return written >= 0 && (size_t)written < sizeof(line) && fputs(line, file) != EOF;
}
static bool write_attention_many(const char *path, size_t count, bool unique) {
    char temporary[320], line[512]; FILE *file; size_t i; int written;
    written = snprintf(temporary, sizeof(temporary), "%s.tmp.%ld", path, (long)getpid());
    if (written < 0 || (size_t)written >= sizeof(temporary) || !(file = fopen(temporary, "w"))) return false;
    if (fputs("HYDRA_ATTENTION\t1\n", file) == EOF) { fclose(file); unlink(temporary); return false; }
    for (i = 0U; i < count; i++) {
        if (!write_attention_many_item(file, i, unique)) { fclose(file); unlink(temporary); return false; }
    }
    written = snprintf(line, sizeof(line), "END\t%zu\t0\t0\n", count);
    if (written < 0 || (size_t)written >= sizeof(line) || fputs(line, file) == EOF || fclose(file) != 0 || rename(temporary, path) != 0) { unlink(temporary); return false; }
    return true;
}
/* The two gates of the fixture store are always among the decisions. */
static void attention_capacity_cases(struct session *session, const char *path) {
    bool wrote;
    wrote = write_attention_many(path, 512U, true); if (wrote) { attention_refresh(session); result(wait_for_marker(session, "Decisions 514", 3000), "512 unique items are accepted"); } else result(false, "512 unique items fixture writes atomically");
    wrote = write_attention_many(path, 513U, true); if (wrote) { attention_refresh(session); result(wait_for_marker(session, "reading it failed", 3000), "513 unique items reject atomically"); } else result(false, "513 unique items fixture writes atomically");
    wrote = write_attention_many(path, 1024U, false); if (wrote) { attention_refresh(session); result(wait_for_marker(session, "Decisions 3", 3000), "1024 duplicate wire items are accepted"); } else result(false, "1024 duplicate wire fixture writes atomically");
    wrote = write_attention_many(path, 1025U, false); if (wrote) { attention_refresh(session); result(wait_for_markers(session, "reading it failed", "Approve S: T-0", 3000), "1025 wire items reject atomically"); } else result(false, "1025 wire fixture writes atomically");
}
/* Every client also refreshes on its own every two seconds from the same
 * fixture and seen store, and a refresh requested while a load is in flight
 * joins that load, which may predate the latest change. Refresh until the
 * expected screen appears, within one bounded deadline. */
static bool refresh_until(struct session *session, const char *marker, const char *second, long timeout_ms) {
    bool shown = false; long long end = monotonic_ms() + timeout_ms;
    while (!shown && monotonic_ms() < end) {
        attention_refresh(session);
        shown = wait_for_markers(session, marker, second, 1000);
    }
    return shown;
}
/* A seen result collapses into the Seen group and leaves Ready for review;
 * another client of the same user shows it after its next refresh. */
static void attention_seen_group(struct session *left, struct session *right) {
    /* From the top: the approval, the two gates, then the result. */
    session_drain(left); write_input(left->master, "kkkkkkkkjjj", 11U); write_input(left->master, "s", 1U);
    result(wait_for_markers(left, "Seen 1", "marked seen; enter shows them", 1500) && !wait_for_marker(left, "Ready for review 1", 300),
           "a seen result moves to the collapsed Seen group");
    session_drain(left); write_input(left->master, "jjjjjjjjjjjjjjjj", 16U); write_input(left->master, "\r", 1U);
    result(wait_for_marker(left, "enter hides them", 1000), "Enter expands the Seen group");

    result(refresh_until(right, "Seen 1", "Approve S-1: T-1", 8000),
           "another client of the same user shows the marker after refresh");
}
/* Seen markers persist per user: a new client starts with them. */
static void attention_restart(const char *tui, const char *hydra, const char *fake_bin) {
    struct session third;
    if (!result(open_session(&third, tui, hydra, fake_bin, 100, 30) == 0, "open attention client after restart")) return;
    (void)wait_for_raw(&third); (void)wait_for_model(&third); write_input(third.master, "2", 1U);
    /* The seen store is read asynchronously, and the clients that just quit
     * may still hold its lock: refresh within one bounded deadline. */
    result(refresh_until(&third, "Seen 1", "Decisions 3", 8000), "seen markers survive a TUI restart");
    write_input(third.master, "q", 1U); result(wait_for_exit(&third) == 0 && terminal_restored(&third), "restarted attention client restores terminal"); close_session(&third);
}
static void test_attention_clients(const char *tui, const char *hydra, const char *fake_bin) {
    struct session left, right;
    char path[256], fail[256], seen[256]; FILE *file;
    const char *initial = "HYDRA_ATTENTION\t1\nITEM\tworkflow\tapproval\tdecision-needed\t/project\tlocal\tT-1\tR-1\tS-1\t1\thead-1\tinstance-1\trequest-1\tspec-1\t1111111111111111111111111111111111111111111111111111111111111111\t1111111111111111111111111111111111111111111111111111111111111111\tfresh\tworkflow-request\t1\nITEM\tworkflow\tresult\tverification-ready\t/project\tlocal\tT-2\tR-2\tS-2\t1\thead-2\tinstance-2\t-\tspec-2\t2222222222222222222222222222222222222222222222222222222222222222\t2222222222222222222222222222222222222222222222222222222222222222\tfresh\tworkflow-evidence\t1\nITEM\tfleet\tunknown\tprovider\t/project\tremote\tT-3\tR-3\tS-3\t1\thead-3\tinstance-3\t-\t-\t3333333333333333333333333333333333333333333333333333333333333333\t3333333333333333333333333333333333333333333333333333333333333333\tunknown\tunavailable\t0\nEND\t3\t0\t0\n";
    const char *reordered = "HYDRA_ATTENTION\t1\nITEM\tworkflow\tresult\tverification-ready\t/project\tlocal\tT-2\tR-2\tS-2\t1\thead-2\tinstance-2\t-\tspec-2\t2222222222222222222222222222222222222222222222222222222222222222\t2222222222222222222222222222222222222222222222222222222222222222\tfresh\tworkflow-evidence\t1\nITEM\tworkflow\tapproval\tdecision-needed\t/project\tlocal\tT-1\tR-1\tS-1\t1\thead-1\tinstance-1\trequest-1\tspec-1\t1111111111111111111111111111111111111111111111111111111111111111\t1111111111111111111111111111111111111111111111111111111111111111\tfresh\tworkflow-request\t1\nITEM\tworkflow\tapproval\tdecision-needed\t/project\tlocal\tT-1\tR-1\tS-1\t1\thead-1\tinstance-1\trequest-1\tspec-1\t1111111111111111111111111111111111111111111111111111111111111111\t1111111111111111111111111111111111111111111111111111111111111111\tfresh\tworkflow-request\t1\nITEM\tfleet\tunknown\tprovider\t/project\tremote\tT-3\tR-3\tS-3\t1\thead-3\tinstance-3\t-\t-\t3333333333333333333333333333333333333333333333333333333333333333\t3333333333333333333333333333333333333333333333333333333333333333\tunknown\tunavailable\t0\nEND\t4\t0\t0\n";
    const char *mutated = "HYDRA_ATTENTION\t1\nITEM\tworkflow\tresult\tverification-ready\t/project\tlocal\tT-2\tR-2\tS-2\t1\thead-2\tinstance-2\t-\tspec-2\t2222222222222222222222222222222222222222222222222222222222222222\t2222222222222222222222222222222222222222222222222222222222222222\tfresh\tworkflow-evidence\t1\nITEM\tworkflow\tapproval\trevision-mutated\t/project\tlocal\tT-1\tR-1\tS-1\t1\thead-1\tinstance-1\trequest-1\tspec-1\t4444444444444444444444444444444444444444444444444444444444444444\t1111111111111111111111111111111111111111111111111111111111111111\tfresh\tworkflow-request\t1\nEND\t2\t0\t0\n";
    if (attention_paths(path, sizeof(path), fail, sizeof(fail))) return;
    if (!write_attention_fixture(path, initial)) return;
    if (snprintf(seen, sizeof(seen), "%s.seen", path) >= (int)sizeof(seen)) return;
    unlink(seen);
    setenv("HYDRA_TEST_SEEN_FILE", seen, 1);
    setenv("HYDRA_ATTENTION_FIXTURE", path, 1);
    (void)setenv("HYDRA_TEST_ATTENTION_FAIL_FILE", fail, 1);
    if (!result(open_session(&left, tui, hydra, fake_bin, 100, 30) == 0, "open first attention client")) goto cleanup;
    if (!result(open_session(&right, tui, hydra, fake_bin, 100, 30) == 0, "open second attention client")) { close_session(&left); goto cleanup; }
    result(wait_for_raw(&left) && wait_for_raw(&right), "both attention clients enter raw mode"); write_input(left.master, "2", 1U); write_input(right.master, "2", 1U);
    result(wait_for_markers(&left, "Decisions 3", "Ready for review 1", 3000) && wait_for_markers(&right, "Decisions 3", "Ready for review 1", 3000), "both clients list the approval and the result");
    write_input(left.master, "s", 1U); result(wait_for_markers(&left, "Seen, but still needs your decision", "Decisions 3", 1500), "a seen approval stays listed until decided"); result(wait_for_marker(&right, "step S-1   new", 1500), "second client is unchanged until it refreshes");
    session_drain(&left); write_attention_fixture(path, reordered); attention_refresh(&left); result(wait_for_attention_order(&left), "pure reorder applies with unchanged sections"); write_input(left.master, "[", 1U); result(wait_for_marker(&left, "Task        T-1", 1000), "pure reorder retains selected LEFT identity"); write_input(left.master, "]", 1U);
    session_drain(&left); write_attention_fixture(path, mutated); attention_refresh(&left); result(wait_for_markers(&left, "Repairs 2", "step S-1   new", 3000), "semantic revision mutation is unseen in applied refresh");
    write_attention_fixture(path, "HYDRA_ATTENTION\t1\nITEM\tbroken\n"); session_drain(&left); attention_refresh(&left); result(wait_for_marker(&left, "reading it failed", 3000), "malformed refresh preserves last good snapshot");
    attention_expect_stale(&left, path, "HYDRA_ATTENTION\t1\nITEM\tworkflow\tapproval\tbad\t/project\tlocal\tT-1\tR-1\tS-1\t1\thead\tinstance\trequest\tbinding\t1111111111111111111111111111111111111111111111111111111111111111\t1111111111111111111111111111111111111111111111111111111111111111\tfresh\tworkflow-request\t1\n", "missing END rejects atomically");
    attention_expect_stale(&left, path, "HYDRA_ATTENTION\t1\nEND\t0\t0\t0\ntrailing\n", "trailing bytes reject atomically");
    attention_expect_stale(&left, path, "HYDRA_ATTENTION\t1\nITEM\tworkflow\tapproval\tbad\t/project\tlocal\tT-1\tR-1\tS-1\t1\thead\tinstance\trequest\tbinding\tZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZ\t1111111111111111111111111111111111111111111111111111111111111111\tfresh\tworkflow-request\t1\nEND\t1\t0\t0\n", "bad digest rejects atomically");
    attention_expect_stale(&left, path, "HYDRA_ATTENTION\t1\nITEM\tworkflow\tapproval\tbad\t/project\tlocal\tT-1\tR-1\tS-1\t1\thead\tinstance\trequest\tbinding\t1111111111111111111111111111111111111111111111111111111111111111\t1111111111111111111111111111111111111111111111111111111111111111\tfresh\tworkflow-request\t1\nITEM\tworkflow\tapproval\tother\t/project\tlocal\tT-1\tR-1\tS-1\t1\thead\tinstance\trequest\tbinding\t1111111111111111111111111111111111111111111111111111111111111111\t1111111111111111111111111111111111111111111111111111111111111111\tfresh\tworkflow-request\t1\nEND\t2\t0\t0\n", "conflicting duplicate rejects atomically");
    attention_expect_stale(&left, path, "HYDRA_ATTENTION\t1\nEND\t0\t0\t1\n", "contradictory END flags reject atomically");
    attention_capacity_cases(&left, path);
    session_drain(&left); write_attention_fixture(path, "HYDRA_ATTENTION\t1\nEND\t0\t0\t0\n"); attention_refresh(&left); result(wait_for_markers(&left, "Decisions 2", "Repairs 2", 3000), "empty complete snapshot is accepted");
    write_attention_fixture(path, initial); file = fopen(fail, "w"); if (file) fclose(file); session_drain(&left); attention_refresh(&left); result(wait_for_marker(&left, "reading it failed", 3000), "failed reconnect is explicit unavailable"); unlink(fail);
    result(refresh_until(&right, "Decisions 3", "Ready for review 1", 8000), "second client recovers the restored snapshot");
    session_drain(&left); attention_refresh(&left); result(wait_for_markers(&left, "Decisions 3", "seen   run R-1   step S-1", 3000), "successful LEFT reconnect keeps the seen approval listed");
    attention_seen_group(&left, &right);
    write_input(left.master, "q", 1U); write_input(right.master, "q", 1U); result(wait_for_exit(&left) == 0 && terminal_restored(&left), "first attention client restores terminal"); result(wait_for_exit(&right) == 0 && terminal_restored(&right), "second attention client restores terminal"); close_session(&left); close_session(&right);
    attention_restart(tui, hydra, fake_bin);
cleanup: unlink(path); unlink(seen); unsetenv("HYDRA_ATTENTION_FIXTURE"); unsetenv("HYDRA_TEST_ATTENTION_FAIL_FILE"); unsetenv("HYDRA_TEST_SEEN_FILE");
}
/* A failed check is listed under Failed as a sentence naming the plan, the
 * step and the requirements it decides; marking it seen keeps it listed until
 * the run is resolved. Version 3 appends the presentation detail. */
static void test_attention_failure(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char path[256], fail[256], seen[256];
    const char *fixture = "HYDRA_ATTENTION\t3\n"
        "ITEM\tworkflow records\tresult\tresult_ready\tproject_1\t-\t-\trun_1\timplement\tattempt-1\thead_1\tinstance_1\t-\t-\t5555555555555555555555555555555555555555555555555555555555555555\t6666666666666666666666666666666666666666666666666666666666666666\tfresh\tworkflow-evidence\t1\tplan-x\t-\n"
        "ITEM\tworkflow records\tfailure\tcheck_failed\tproject_1\t-\t-\trun_1\trepo-check\tattempt-1\thead_1\tinstance_1\t-\t-\t7777777777777777777777777777777777777777777777777777777777777777\t8888888888888888888888888888888888888888888888888888888888888888\tfresh\tworkflow-evidence\t1\tplan-x\treq-a, req-b\n"
        "END\t2\t0\t0\n";
    if (attention_paths(path, sizeof(path), fail, sizeof(fail))) return;
    if (snprintf(seen, sizeof(seen), "%s.failure-seen", path) >= (int)sizeof(seen)) return;
    if (!result(write_attention_fixture(path, fixture), "failure attention fixture writes")) return;
    unlink(seen);
    setenv("HYDRA_TEST_SEEN_FILE", seen, 1);
    setenv("HYDRA_ATTENTION_FIXTURE", path, 1);
    if (!result(open_session(&session, tui, hydra, fake_bin, 120, 30) == 0, "open failure attention terminal")) goto cleanup;
    result(wait_for_raw(&session), "failure attention terminal enters raw mode");
    (void)wait_for_model(&session);
    write_input(session.master, "2", 1U);
    result(wait_for_markers(&session, "Failed 1", "Check failed: plan-x", 3000), "a failed check is listed under Failed, named by its plan");
    result(wait_for_markers(&session, "step repo-check", "req-a, req-b", 1000), "the failure names its step and the requirements it decides");
    result(screen_row_order(&session, "Failed 1", "Ready for review 1"), "failures are listed before results to review");
    session_drain(&session);
    write_input(session.master, "jj", 2U);
    result(wait_for_marker(&session, "failed its check; review the log", 1000),
           "the failure can be selected and explains itself in plain language");
    write_input(session.master, "s", 1U);
    result(wait_for_markers(&session, "Marked seen", "Failed 1", 1500), "s on a failure keeps it listed under Failed");
    result(wait_for_marker(&session, "Seen, but still needs your decision", 1000),
           "the detail says a seen failure still needs a decision");
    result(wait_for_marker(&session, "The review has the failed requirement and its log", 1000), "the detail says where the evidence is");
    attention_refresh(&session);
    result(wait_for_markers(&session, "Failed 1", "Check failed: plan-x", 3000), "a seen failure is still listed after a refresh");
    write_input(session.master, "[", 1U);
    result(wait_for_markers(&session, "Route       workflow-evidence", "navigable", 1000), "a failure routes to its evidence review");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "failure attention exits with terminal restored");
    close_session(&session);
cleanup:
    unlink(path); unlink(seen); unsetenv("HYDRA_ATTENTION_FIXTURE"); unsetenv("HYDRA_TEST_SEEN_FILE");
}

/* Help longer than the screen scrolls: j and the arrows reach its last
 * group at 80x24 (the agent-layer chords), k and Page Up come back to its
 * first (the keys of the view). */
static void test_help_scroll(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    int i;
    if (!result(open_session(&session, tui, hydra, fake_bin, 80, 24) == 0, "open help terminal")) return;
    result(wait_for_raw(&session), "help terminal enters raw mode");
    (void)wait_for_model(&session);
    write_input(session.master, "1?", 2U);
    result(wait_for_markers(&session, "KEYBOARD HELP", "Heads", 1000) && !wait_for_marker(&session, "send that key to the agent", 300),
           "help opens on the view's own keys; at 80x24 the rest is below");
    for (i = 0; i < 40; i++) write_input(session.master, i % 2 ? "j" : "\033[B", i % 2 ? 1U : 3U);
    result(wait_for_marker(&session, "send that key to the agent", 1000), "scrolling reaches the last help line at 80x24");
    write_input(session.master, "\033[5~kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk", 46U);
    result(wait_for_marker(&session, "Heads", 1000), "scrolling back reaches the first help group");
    write_input(session.master, "\033", 1U);
    result(wait_for_marker(&session, "\xe2\x97\x86 hydra", 1000), "Esc closes the scrolled help");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "help scroll exits with terminal restored");
    close_session(&session);
}

/* Records the argv of the Inbox's decisions and restarts. fake-hydra writes
 * one argument per line to the named file. The terminal keeps reading while
 * it waits, as a real one does: the program draws before it runs the
 * command, and a PTY with a small buffer (macOS) blocks that write until
 * somebody reads it. */
static bool inbox_argv(struct session *session, const char *path, const char *expected, long timeout_ms) {
    char text[4096] = ""; long long end = monotonic_ms() + timeout_ms;
    bool read = false;
    while (monotonic_ms() < end) {
        session_drain(session);
        FILE *file = fopen(path, "r");
        if (file) {
            size_t length = fread(text, 1U, sizeof(text) - 1U, file);
            text[length] = '\0'; fclose(file); read = true;
            if (!strcmp(text, expected)) return true;
        }
        sleep_ms(20);
    }
    fprintf(stderr, "  %s: %s\n%s", path, read ? "argv recorded:" : "no argv recorded", text);
    return false;
}

/* Y and N act in Inbox: the confirmation names the exact run, step and
 * request; its default (Enter) and n send nothing; y sends exactly that
 * request for that run to the workflow control owner. */
static void test_inbox_decisions(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char argv_path[256];
    snprintf(argv_path, sizeof(argv_path), "/tmp/hydra-inbox-control-%ld", (long)getpid());
    unlink(argv_path);
    setenv("HYDRA_TEST_CONTROL_ARGV", argv_path, 1);
    if (!result(open_session(&session, tui, hydra, fake_bin, 120, 30) == 0, "open Inbox decision terminal")) goto cleanup;
    (void)wait_for_raw(&session);
    (void)wait_for_model(&session);
    write_input(session.master, "2", 1U);
    result(wait_for_markers(&session, "Approve S-1: T-1", "Y  Approve", 3000), "the 2 tab opens Inbox on the approval and its answers");
    write_input(session.master, "Y", 1U);
    result(wait_for_markers(&session, "Approve request", "Approve S-1?", 1000) && wait_for_markers(&session, "Run R-1", "Request request-1", 1000),
           "Y asks to approve, naming the exact run, step and request");
    write_input(session.master, "\r", 1U);
    result(wait_for_marker(&session, "Nothing was decided", 1000) && !marker_file_exists(argv_path), "Enter on the question is Cancel: nothing is sent");
    write_input(session.master, "Y", 1U);
    (void)wait_for_marker(&session, "Approve request", 1000);
    write_input(session.master, "y", 1U);
    result(inbox_argv(&session, argv_path, "workflow\n--workspace-control\nR-1\napprove\nrequest-1\n", 3000),
           "y approves exactly that run's request through the workflow control owner");
    unlink(argv_path);
    write_input(session.master, "N", 1U);
    result(wait_for_markers(&session, "Reject request", "fails at this step and stops", 1000), "N asks to reject, saying what it does");
    write_input(session.master, "n", 1U);
    result(wait_for_marker(&session, "Nothing was decided", 1000) && !marker_file_exists(argv_path), "n declines a rejection: nothing is sent");
    write_input(session.master, "N", 1U);
    (void)wait_for_marker(&session, "Reject request", 1000);
    write_input(session.master, "y", 1U);
    result(inbox_argv(&session, argv_path, "workflow\n--workspace-control\nR-1\nreject\nrequest-1\n", 3000),
           "y rejects exactly that run's request");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "Inbox decision terminal restores");
    close_session(&session);
cleanup:
    unlink(argv_path); unsetenv("HYDRA_TEST_CONTROL_ARGV");
}

/* R on a stopped terminal in Inbox restarts it with hydra resume --terminal
 * after a confirmation; nothing runs when it is declined. */
/* What the agent of agent-waiting.tsv's head waits for now: the record its
 * hooks write, replaced whole as they replace it. */
static bool write_waiting(const char *store, const char *record) {
    char path[PATH_MAX + 256];
    snprintf(path, sizeof(path), "%s/home/state/v2/projects/project_00000000000000f1/heads/head_aaaaaaaaaaaaaaaa/"
             "instances/instance_aaaaaaaaaaaaaaaa/waiting", store);
    return write_attention_fixture(path, record);
}

/* An agent that asks is a decision; s puts that wait away and no other, and o
 * goes to the terminal where it is answered. */
static void test_inbox_waiting(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char heads[4096], store[PATH_MAX + 32], nothing[] = "/tmp/hydra-inbox-waiting.XXXXXX";
    const char *built;
    int fd = mkstemp(nothing);
    if (!result(fd >= 0, "create the attention answer of the waiting-agent terminal")) return;
    close(fd);
    result(write_attention_fixture(nothing, "HYDRA_ATTENTION\t1\nEND\t0\t0\t0\n"), "nothing else needs the user");
    setenv("HYDRA_ATTENTION_FIXTURE", nothing, 1);
    fixture_path(heads, sizeof(heads), "agent-waiting.tsv");
    setenv("HYDRA_TUI_FIXTURE", heads, 1);
    built = fixture_store();
    snprintf(store, sizeof(store), "%s", built ? built : "");
    result(built && open_session(&session, tui, hydra, fake_bin, 120, 30) == 0, "open the waiting-agent terminal");
    unsetenv("HYDRA_TUI_FIXTURE");
    unsetenv("HYDRA_ATTENTION_FIXTURE");
    if (!built) goto cleanup;
    (void)wait_for_model(&session);
    result(wait_for_marker(&session, "needs you", 5000), "Work says that the head needs the user");
    write_input(session.master, "2", 1U);
    result(wait_for_markers(&session, "Needs permission: feature-live", "Bash: make install", 5000),
           "Inbox lists the agent that asks for permission, with what it wants to run");
    write_input(session.master, "s", 1U);
    result(wait_for_marker(&session, " 0   1 seen", 2000),
           "s puts the wait away");
    result(write_waiting(store, "1788786009\tquestion\tfixture\tWhich colour?\n"), "the agent asks something else");
    result(wait_for_markers(&session, "Has a question: feature-live", "Which colour?", 8000), "its next wait is listed again");
    write_input(session.master, "o", 1U);
    result(wait_for_marker(&session, "Answer it in its", 3000), "o opens the head's terminal in Work");
    result(write_waiting(store, ""), "the question is answered");
    result(wait_for_marker(&session, "running   codex", 8000), "and the head no longer needs the user");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "the waiting-agent terminal restores");
    close_session(&session);
cleanup:
    unlink(nothing);
}

/* The request behind a wait of that head, as its hook records it, with this
 * process as the hook that stays for the answer. */
static bool write_request(const char *store, const char *name, const char *text, const char *questions) {
    char directory[PATH_MAX + 256], path[PATH_MAX + 288], pid[32];
    snprintf(directory, sizeof(directory), "%s/home/state/v2/projects/project_00000000000000f1/heads/head_aaaaaaaaaaaaaaaa/"
             "instances/instance_aaaaaaaaaaaaaaaa/requests", store);
    if (mkdir(directory, 0700) != 0 && errno != EEXIST) return false;
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    if (mkdir(path, 0700) != 0) return false;
    snprintf(pid, sizeof(pid), "%ld\n", (long)getpid());
    snprintf(path, sizeof(path), "%s/%s/text", directory, name);
    if (!write_attention_fixture(path, text)) return false;
    snprintf(path, sizeof(path), "%s/%s/questions", directory, name);
    if (questions && !write_attention_fixture(path, questions)) return false;
    snprintf(path, sizeof(path), "%s/%s/listener", directory, name);
    return write_attention_fixture(path, pid);
}

#define REPLY_WAIT "reply\nfeature-live\n--wait\ninstance_aaaaaaaaaaaaaaaa:"

/* Three agents' worth of waits answered from Inbox without a terminal: a
 * permission, a question and a finished turn, each for exactly its wait. */
static void test_inbox_reply(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char heads[4096], store[PATH_MAX + 32], argv_path[256], nothing[] = "/tmp/hydra-inbox-reply.XXXXXX";
    const char *built;
    int fd = mkstemp(nothing);
    if (!result(fd >= 0, "create the attention answer of the reply terminal")) return;
    close(fd);
    result(write_attention_fixture(nothing, "HYDRA_ATTENTION\t1\nEND\t0\t0\t0\n"), "nothing else needs the user");
    snprintf(argv_path, sizeof(argv_path), "/tmp/hydra-inbox-reply-argv-%ld", (long)getpid());
    unlink(argv_path);
    setenv("HYDRA_ATTENTION_FIXTURE", nothing, 1);
    setenv("HYDRA_TEST_REPLY_ARGV", argv_path, 1);
    fixture_path(heads, sizeof(heads), "agent-waiting.tsv");
    setenv("HYDRA_TUI_FIXTURE", heads, 1);
    built = fixture_store();
    snprintf(store, sizeof(store), "%s", built ? built : "");
    result(built && write_request(store, "1788786001-7", "command: make install\n  --prefix /opt\n", NULL) &&
           write_waiting(store, "1788786001\tpermission\t-/Bash/7\tBash: make install\n"), "the hook that asks for permission waits for an answer");
    result(built && open_session(&session, tui, hydra, fake_bin, 120, 36) == 0, "open the reply terminal");
    unsetenv("HYDRA_TUI_FIXTURE");
    if (!built) goto cleanup;
    (void)wait_for_model(&session);
    write_input(session.master, "2", 1U);
    result(wait_for_markers(&session, "--prefix /opt", "N  Refuse", 5000), "Inbox shows the whole request and how to answer it");
    write_input(session.master, "Y", 1U);
    result(wait_for_marker(&session, "Allow this once", 2000), "Y asks first");
    write_input(session.master, "\r", 1U);
    result(wait_for_marker(&session, "Nothing was sent", 2000) && !marker_file_exists(argv_path), "Enter on the question is Cancel: nothing is sent");
    write_input(session.master, "Y", 1U);
    (void)wait_for_marker(&session, "Allow this once", 2000);
    write_input(session.master, "y", 1U);
    result(inbox_argv(&session, argv_path, REPLY_WAIT "1788786001:-/Bash/7\n--allow\n", 3000), "y allows exactly that request");
    /* Keys typed while hydra still runs are not read: wait until it is done. */
    (void)wait_for_marker(&session, "Allow sent: feature-live", 3000);
    unlink(argv_path);
    write_input(session.master, "N", 1U);
    result(wait_for_marker(&session, "What to do instead", 2000), "N offers to say why");
    write_input(session.master, "use make check\r", 15U);
    result(inbox_argv(&session, argv_path, REPLY_WAIT "1788786001:-/Bash/7\n--deny\n--\nuse make check\n", 3000), "a refusal carries its reason");
    result(wait_for_markers(&session, "did not get your reply", "You wrote:", 3000), "a reply that was not delivered is shown with its reason and text");
    unlink(argv_path);
    write_input(session.master, "\033", 1U);
    result(write_request(store, "1788786002-8", "Which colour?\n  1. Red\n  2. Blue\n\nWhich size?\n  1. S\n  2. L\n",
                         "0\tWhich colour?\tRed\tBlue\n0\tWhich size?\tS\tL\n") &&
           write_waiting(store, "1788786002\tquestion\t-/AskUserQuestion/8\tWhich colour?\n"), "the agent asks two questions");
    result(wait_for_marker(&session, "Has a question: feature-live", 8000), "they are listed");
    write_input(session.master, "a", 1U);
    result(wait_for_markers(&session, "2. Blue", "Answer 2", 2000), "a shows the options with a field for each question");
    write_input(session.master, "2\r", 2U);
    write_input(session.master, "\r", 1U);
    result(wait_for_marker(&session, "Write an answer", 2000) && !marker_file_exists(argv_path), "an answer left empty is not sent");
    write_input(session.master, "medium\r", 7U);
    result(inbox_argv(&session, argv_path, REPLY_WAIT "1788786002:-/AskUserQuestion/8\n--answer\n2\n--answer\nmedium\n", 3000),
           "each question gets its answer");
    unlink(argv_path);
    result(write_request(store, "turn", "All done.\nShall I open a pull request?\n", NULL) &&
           write_waiting(store, "1788786003\tturn\tturn\t-\n"), "the agent finishes its turn");
    result(wait_for_markers(&session, "Your turn: feature-live", "Shall I open a pull request?", 8000), "Inbox shows what it said");
    write_input(session.master, "a", 1U);
    (void)wait_for_marker(&session, "Your message", 2000);
    write_input(session.master, "-- yes, a draft\r", 16U);
    result(inbox_argv(&session, argv_path, REPLY_WAIT "1788786003:turn\n--\n-- yes, a draft\n", 3000), "a writes the next message to it, as typed");
    (void)wait_for_marker(&session, "Sent: feature-live", 3000);
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "the reply terminal restores");
    close_session(&session);
cleanup:
    unsetenv("HYDRA_ATTENTION_FIXTURE"); unsetenv("HYDRA_TEST_REPLY_ARGV");
    unlink(nothing); unlink(argv_path);
}

/* The feedback on a head's pull request is in Inbox and its state in Work. F
 * sends a group to the agent, for text of outsiders only after a question, and
 * r shows that text first. */
static void test_inbox_pull(const char *tui, const char *hydra, const char *fake_bin) {
    static const char record[] =
        "HYDRA_PR\t1\nPR\t7\topen\t0\tabc\tchanges_requested\thttps://github.com/o/r/pull/7\nCHECKS\t3\t1\t0\t4\n"
        "ITEM\tchecks\tC\tnew\tCI / unit\tjob 11\thttps://github.com/o/r/job/11\t\n"
        "ITEM\toutside\tO\tnew\tstranger (not a member)\tsrc/a.c:3\thttps://github.com/o/r/7#O\tFirst line\\nsecond \\\\n line\n"
        "GROUP\tchecks\t11-1\t1\t1\nGROUP\toutside\t22-2\t1\t1\nEND\t1788786009\n";
    struct session session;
    char heads[4096], path[PATH_MAX + 256], argv_path[64], changed[sizeof(record)], nothing[] = "/tmp/hydra-inbox-pull.XXXXXX";
    const char *built;
    int fd = mkstemp(nothing);
    if (!result(fd >= 0, "create the attention answer of the pull request terminal")) return;
    close(fd);
    result(write_attention_fixture(nothing, "HYDRA_ATTENTION\t1\nEND\t0\t0\t0\n"), "nothing else waits");
    snprintf(argv_path, sizeof(argv_path), "/tmp/hydra-inbox-pr-%ld", (long)getpid());
    unlink(argv_path);
    setenv("HYDRA_TEST_PR_ARGV", argv_path, 1);
    setenv("HYDRA_ATTENTION_FIXTURE", nothing, 1);
    fixture_path(heads, sizeof(heads), "agent-waiting.tsv");
    setenv("HYDRA_TUI_FIXTURE", heads, 1);
    built = fixture_store();
    snprintf(path, sizeof(path), "%s/home/state/v2/projects/project_00000000000000f1/heads/head_aaaaaaaaaaaaaaaa/pull-request",
             built ? built : "");
    if (!result(built && mkdir(path, 0700) == 0, "the head has a pull request record")) goto cleanup;
    strncat(path, "/status", sizeof(path) - strlen(path) - 1U);
    result(write_attention_fixture(path, record), "write the pull request record");
    if (!result(open_session(&session, tui, hydra, fake_bin, 120, 30) == 0, "open the pull request terminal")) goto cleanup;
    (void)wait_for_model(&session);
    write_input(session.master, "2", 1U);
    result(wait_for_markers(&session, "Checks failed: feature-live", "Comments from outside: feature-live", 5000),
           "Inbox lists failed checks and outside comments apart");
    result(wait_for_markers(&session, "stranger (not a member), src/a.c:3", "second \\n line", 2000), "a comment is shown line by line");
    write_input(session.master, "r", 1U);
    result(wait_for_marker(&session, "EXACT TEXT FOR THE AGENT", 3000), "r shows exactly what the agent would get");
    write_input(session.master, "\033", 1U);
    result(wait_for_marker(&session, "Needs you", 2000), "and Esc closes it");
    unlink(argv_path);
    write_input(session.master, "F", 1U);
    result(wait_for_marker(&session, "Send outside comments", 2000) && access(argv_path, F_OK) != 0, "F asks before it sends what outsiders wrote");
    snprintf(changed, sizeof(changed), "%s", record);
    memcpy(strstr(changed, "22-2"), "33-3", 4U);
    memcpy(strstr(changed, "PR\t7"), "PR\t8", 4U); /* what the list shows beside the dialog */
    result(write_attention_fixture(path, changed) && wait_for_marker(&session, "PR 8", 8000),
           "another comment arrives while the question is open");
    write_input(session.master, "y", 1U);
    result(inbox_argv(&session, argv_path, "pr\nfeature-live\n--send\n--group\noutside\n--revision\n22-2\n", 3000),
           "and sends only the comments it asked about, so hydra refuses the change");
    (void)wait_for_marker(&session, "Sent to the agent of feature-live", 3000);
    unlink(argv_path);
    write_input(session.master, "j", 1U);
    result(wait_for_marker(&session, "CI / unit", 2000), "the failed check names itself");
    (void)screen_loses(&session, "Sent to the agent of feature-live", 10000); /* the first one's toast */
    write_input(session.master, "F", 1U);
    result(inbox_argv(&session, argv_path, "pr\nfeature-live\n--send\n--group\nchecks\n--revision\n11-1\n", 3000),
           "one key sends a failed check");
    (void)wait_for_marker(&session, "Sent to the agent of feature-live", 3000);
    write_input(session.master, "1", 1U);
    result(wait_for_marker(&session, "1 check failed", 3000), "Work shows the state of the pull request");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "the pull request terminal restores");
    close_session(&session);
cleanup:
    unlink(nothing); unlink(argv_path);
    unsetenv("HYDRA_TEST_PR_ARGV"); unsetenv("HYDRA_TUI_FIXTURE"); unsetenv("HYDRA_ATTENTION_FIXTURE");
}

/* Moves down the list until the selected item's detail shows the text. Each
 * move waits until another item is selected, however slow the frame is: a
 * second key sent meanwhile would go past the item. The selected row's place
 * does not tell, because a notice above the list moves every row. */
static bool inbox_move_to(struct session *session, const char *text) {
    for (int i = 0; i < 8; i++) {
        long long deadline = monotonic_ms() + 10000;
        char before[256], now[256];
        if (wait_for_marker(session, text, 300)) return true;
        inbox_selected_text(session, before, sizeof(before));
        write_input(session->master, "j", 1U);
        do {
            char bytes[4096];
            if (read_marker_output(session, bytes, sizeof(bytes)) <= 0) sleep_ms(10);
            inbox_selected_text(session, now, sizeof(now));
        } while (!strcmp(now, before) && monotonic_ms() < deadline);
    }
    return wait_for_marker(session, text, 300);
}

static void test_inbox_restart(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char argv_path[256];
    snprintf(argv_path, sizeof(argv_path), "/tmp/hydra-inbox-resume-%ld", (long)getpid());
    unlink(argv_path);
    setenv("HYDRA_TEST_RESUME_ARGV", argv_path, 1);
    if (!result(open_session(&session, tui, hydra, fake_bin, 120, 30) == 0, "open Inbox restart terminal")) goto cleanup;
    (void)wait_for_raw(&session);
    (void)wait_for_model(&session);
    write_input(session.master, "2", 1U);
    (void)wait_for_marker(&session, "Terminal stopped: feature-stale", 3000);
    result(inbox_move_to(&session, "R  Restart its terminal"), "a stopped terminal offers R to restart it");
    write_input(session.master, "R", 1U);
    result(wait_for_markers(&session, "Restart terminal", "Restart the terminal of feature-stale?", 1000), "R asks first, naming the head");
    write_input(session.master, "n", 1U);
    result(wait_for_marker(&session, "Terminal not restarted; nothing changed", 1000) && !marker_file_exists(argv_path), "declining restarts nothing");
    write_input(session.master, "R", 1U);
    (void)wait_for_marker(&session, "Restart the terminal of feature-stale?", 1000);
    write_input(session.master, "y", 1U);
    result(inbox_argv(&session, argv_path, "resume\n--terminal\nfeature-stale\n", 3000), "y runs hydra resume --terminal for exactly that head");
    /* Keys typed while the command runs are not kept, q included. */
    result(wait_for_marker(&session, "Terminal of feature-stale restarted", 10000), "the finished restart is reported");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "Inbox restart terminal restores");
    close_session(&session);
cleanup:
    unlink(argv_path); unsetenv("HYDRA_TEST_RESUME_ARGV");
}

/* The Inbox default selection has settled on the decision: its detail
 * offers "Y  Approve", read on the screen as drawn. */
static bool wait_for_default_decision(struct session *session, long timeout_ms) {
    long long deadline = monotonic_ms() + timeout_ms;
    while (monotonic_ms() < deadline) {
        char bytes[4096];
        ssize_t length = read_marker_output(session, bytes, sizeof(bytes));
        if (session_visible(session, "Approve S-1: T-1") && session_visible(session, "Y  Approve")) return true;
        if (length <= 0) sleep_ms(10);
    }
    return false;
}

/* A plan run that succeeded with its worker head still listed is "Ready to
 * land" in Inbox; L asks first, n lands nothing, y runs hydra land with
 * exactly that worker. */
/* A fixture file in the fake hydra's directory. */
static void test_inbox_land(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char argv_path[256], heads[4096], runs[4096];
    int i;
    snprintf(argv_path, sizeof(argv_path), "/tmp/hydra-inbox-land-%ld", (long)getpid());
    fixture_path(heads, sizeof(heads), "native-runs.tsv");
    fixture_path(runs, sizeof(runs), "workflow-runs.tsv");
    unlink(argv_path);
    setenv("HYDRA_TEST_LAND_ARGV", argv_path, 1);
    setenv("HYDRA_TUI_FIXTURE", heads, 1);
    setenv("HYDRA_TEST_WORKFLOW_FIXTURE", runs, 1);
    if (!result(open_session(&session, tui, hydra, fake_bin, 120, 30) == 0, "open Inbox land terminal")) goto cleanup;
    (void)wait_for_raw(&session);
    (void)wait_for_model(&session);
    write_input(session.master, "2", 1U);
    result(wait_for_marker(&session, "Ready to land: kill-dry-run-worker", 4000), "a finished plan run's worker is ready to land");
    /* Until the user moves, Inbox selects the first unseen item, and which
     * item that is changes while the data arrives: the land item alone first,
     * then the decisions beside it, and the decision becomes the default only
     * once the seen markers have been read (here: found unavailable, so every
     * item is unseen). A frame can show the decision row with the land item
     * still selected. Wait until the decision is the selected row, the state
     * the default settles in (its detail offers "Y  Approve"; the land item's
     * offers "L  Land it"), so the "j" below is the first move and chooses the
     * land item for good, not a default the data then takes over. */
    (void)wait_for_default_decision(&session, 12000);
    /* On a slow computer the decision may come later still, and the land item
     * is the default until then. Up from the first item goes nowhere, but
     * makes the selection the user's, so that nothing takes it over. */
    write_input(session.master, "k", 1U);
    (void)wait_for_marker(&session, "nothing says this", 1000);
    (void)inbox_move_to(&session, "Land it in your branch");
    result(session_visible(&session, "L  Land it") && session_visible(&session, "Planned by"),
           "the item offers L to land it");
    write_input(session.master, "L", 1U);
    result(wait_for_markers(&session, "Land result", "Land kill-dry-run-worker?", 4000), "L asks first, naming the worker");
    write_input(session.master, "n", 1U);
    result(wait_for_marker(&session, "Not landed; nothing was changed", 4000) && !marker_file_exists(argv_path), "declining lands nothing");
    write_input(session.master, "L", 1U);
    (void)wait_for_marker(&session, "Land kill-dry-run-worker?", 4000);
    write_input(session.master, "y", 1U);
    result(inbox_argv(&session, argv_path, "land\nkill-dry-run-worker\n", 3000), "y runs hydra land for exactly that worker");
    /* The land's output opens in the viewer, which q closes without
     * quitting; q then quits from the Inbox. */
    result(wait_for_marker(&session, "esc close", 3000), "the land's output opens in the viewer");
    write_input(session.master, "q", 1U);
    for (i = 0; i < 40 && session_visible(&session, "esc close"); i++) { session_drain(&session); sleep_ms(50); }
    result(!session_visible(&session, "esc close") && still_running(&session), "q closes the land output and Hydra keeps running");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "Inbox land terminal restores");
    close_session(&session);
cleanup:
    unlink(argv_path); unsetenv("HYDRA_TEST_LAND_ARGV"); unsetenv("HYDRA_TUI_FIXTURE"); unsetenv("HYDRA_TEST_WORKFLOW_FIXTURE");
}
