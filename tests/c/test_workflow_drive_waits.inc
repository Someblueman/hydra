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

/* A step that ends after the round decided what is ready frees the next one:
 * the run must not stop at the open question beside it. */
static void waiting_released(void) {
    struct wdr_run run; char dir[F_PATH], step[F_PATH], state[64];
    static const char *const steps[][2] = {{"ask", "waiting-approval\n"}, {"done", "succeeded\n"}, {"next", "queued\n"}};
    new_run(&run, dir, "waiting-released");
    put(dir, "graph.tsv", "step\task\tapproval-wait\t-\t0\t0\t-\t-\nstep\tdone\texec\t-\t0\t0\t-\t-\nstep\tnext\texec\tdone\t0\t0\t-\t-\n");
    CHECK(!f_path(step, sizeof(step), dir, "steps") && !mkdir(step, 0700), "steps directory");
    for (size_t i = 0; i < 3; i++) {
        CHECK(!f_format(step, sizeof(step), "%s/steps/%s", dir, steps[i][0]) && !mkdir(step, 0700), "step directory");
        put(step, "state", steps[i][1]);
    }
    CHECK(!wdr_load(&run, dir) && run.count == 3, "load the run");
    CHECK(!wdr_waiting_state(&run), "a run with a step that can start does not wait");
    wdr_step_line(&run, 2, "state", state, sizeof(state));
    CHECK(!strcmp(state, "ready"), "the freed step is ready, not '%s'", state);
    put(step, "state", "succeeded\n");
    CHECK(wdr_waiting_state(&run), "with nothing left to start it waits");
    wdr_free(&run);
}

/* No file can grow, as on a full disk: the decision that the step is ready
 * cannot be recorded, and refreshing must still return. */
static void refresh_unrecorded(void) {
    struct wdr_run run; char dir[F_PATH], state[64]; struct write_limit limit;
    waiting_run(&run, dir, "refresh-unrecorded", "queued\n");
    if (!can_inject_append_failure("refresh-unrecorded", dir, 0, 200, 0)) return;
    write_limit_on(&limit, 0);
    (void)alarm(20);
    wdr_refresh(&run);
    (void)alarm(0);
    write_limit_off(&limit);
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
