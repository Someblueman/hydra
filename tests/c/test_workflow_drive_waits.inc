/* What the driver does when a file it writes cannot be written, or a step's
 * state cannot be read: the run never reports a result it does not have. */

static void waiting_run(struct wdr_run *run, char *dir, const char *name, const char *state) {
    char steps[F_PATH], step[F_PATH];
    new_run(run, dir, name);
    put(dir, "graph.tsv", "step\tone\texec\t-\t0\t0\t-\t-\n");
    CHECK(!f_path(steps, sizeof(steps), dir, "steps") && !mkdir(steps, 0700), "steps directory");
    CHECK(!f_path(step, sizeof(step), steps, "one") && !mkdir(step, 0700), "step directory");
    put(step, "state", state);
    CHECK(!wdr_load(run, dir) && run->count == 1, "load the run");
}

/* The event log is a directory, so no event can be appended. */
static void waiting_unlogged(void) {
    struct wdr_run run; char dir[F_PATH], log[F_PATH], state[64];
    waiting_run(&run, dir, "waiting-unlogged", "waiting-approval\n");
    CHECK(!f_path(log, sizeof(log), dir, "events.jsonl") && !mkdir(log, 0700), "event log");
    CHECK(wdr_event(&run, NULL, "run.created", ""), "the event cannot be recorded");
    CHECK(wdr_waiting_state(&run), "a run whose event is lost still waits for approval");
    wdr_run_line(&run, "state", state, sizeof(state));
    CHECK(!strcmp(state, "waiting-approval"), "recorded state '%s'", state);
    wdr_free(&run);
}

/* No file can grow, as on a full disk: the decision that the step is ready
 * cannot be recorded, and refreshing must still return. */
static void refresh_unrecorded(void) {
    struct wdr_run run; char dir[F_PATH], state[64]; struct rlimit saved, limited;
    waiting_run(&run, dir, "refresh-unrecorded", "queued\n");
    if (!can_inject_append_failure("refresh-unrecorded", dir, 0, 200, 0)) return;
    CHECK(!getrlimit(RLIMIT_FSIZE, &saved) && signal(SIGXFSZ, SIG_IGN) != SIG_ERR, "file size limit");
    limited = saved; limited.rlim_cur = 0;
    CHECK(!setrlimit(RLIMIT_FSIZE, &limited), "set the file size limit");
    (void)alarm(20);
    wdr_refresh(&run);
    (void)alarm(0);
    if (setrlimit(RLIMIT_FSIZE, &saved)) _exit(2);
    wdr_step_line(&run, 0, "state", state, sizeof(state));
    CHECK(!strcmp(state, "queued"), "the step stays queued, not '%s'", state);
    wdr_refresh(&run);
    wdr_step_line(&run, 0, "state", state, sizeof(state));
    CHECK(!strcmp(state, "ready"), "the next poll records the decision, not '%s'", state);
    wdr_free(&run);
}

static void unknown_step_state(void) {
    struct wdr_run run; char dir[F_PATH], state[64]; char *argv[] = {dir, NULL};
    waiting_run(&run, dir, "unknown-step-state", "\n");
    f_hydra = "false";
    CHECK(wdr_main(1, argv) == 1, "a run with a step in no known state does not succeed");
    wdr_run_line(&run, "state", state, sizeof(state));
    CHECK(!strcmp(state, "recovery-required"), "recorded state '%s'", state);
    wdr_free(&run);
}
