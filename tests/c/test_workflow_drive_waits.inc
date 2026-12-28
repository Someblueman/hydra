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

static void two_steps(struct wdr_run *run, char *dir, const char *name, const char *kind, const char *first, const char *second) {
    char step[F_PATH], graph[256];
    new_run(run, dir, name);
    CHECK(!f_format(graph, sizeof(graph), "step\tone\t%s\t-\t0\t0\t-\t-\nstep\ttwo\texec\tone\t0\t0\t-\t-\n", kind), "graph");
    put(dir, "graph.tsv", graph);
    CHECK(!f_path(step, sizeof(step), dir, "steps") && !mkdir(step, 0700), "steps directory");
    CHECK(!f_path(step, sizeof(step), dir, "steps/one") && !mkdir(step, 0700), "first step");
    put(step, "state", first);
    CHECK(!f_path(step, sizeof(step), dir, "steps/two") && !mkdir(step, 0700), "second step");
    put(step, "state", second);
    CHECK(!wdr_load(run, dir) && run->count == 2, "load the run");
}

/* The worker of an interrupted run finished its step after the step behind it
 * was given up: that step runs after all, and never counts as success. */
static void reopened_step(void) {
    struct wdr_run run; char dir[F_PATH], state[64];
    two_steps(&run, dir, "reopened-step", "exec", "recovery-required\n", "cancelled\n");
    wdr_reopen(&run);
    wdr_step_line(&run, 1, "state", state, sizeof(state));
    CHECK(!strcmp(state, "cancelled"), "a step behind an unknown result stays cancelled, not '%s'", state);
    CHECK(!wdr_step_scalar(&run, 0, "state", "succeeded"), "the late result");
    wdr_reopen(&run);
    wdr_step_line(&run, 1, "state", state, sizeof(state));
    CHECK(!strcmp(state, "queued"), "a step behind a known result waits again, not '%s'", state);
    CHECK(!wdr_step_scalar(&run, 1, "state", "cancelled"), "cancel it again");
    put(dir, "cancel-requested", "1\n");
    wdr_reopen(&run);
    wdr_step_line(&run, 1, "state", state, sizeof(state));
    CHECK(!strcmp(state, "cancelled"), "a cancelled run reopens nothing, not '%s'", state);
    wdr_free(&run);
}

/* The time a project's setup takes in a spawn step is not the plan's. */
static void spawn_time(void) {
    struct wdr_run run; char dir[F_PATH], text[32]; long clock = (long)time(NULL);
    two_steps(&run, dir, "spawn-time", "spawn", "running\n", "queued\n");
    put(dir, "compiled.json", "{}\n");
    (void)snprintf(text, sizeof(text), "%ld", clock - 300);
    CHECK(!wdr_step_scalar(&run, 0, "started-at", text), "the setup began five minutes ago");
    (void)snprintf(text, sizeof(text), "%ld", clock - 200);
    CHECK(!wdr_run_scalar(&run, "plan-deadline", text) && !wdr_plan_expired(&run), "a setup that runs does not end the plan");
    (void)snprintf(text, sizeof(text), "%ld", clock - 400);
    CHECK(!wdr_run_scalar(&run, "plan-deadline", text) && wdr_plan_expired(&run), "the time of the steps still counts");
    (void)snprintf(text, sizeof(text), "%ld", clock - 90000);
    CHECK(!wdr_step_scalar(&run, 0, "started-at", text), "a setup that hangs");
    (void)snprintf(text, sizeof(text), "%ld", clock - 2000);
    CHECK(!wdr_run_scalar(&run, "plan-deadline", text) && wdr_plan_expired(&run), "ends with the plan after half an hour");
    wdr_free(&run);
}

/* After a restart of the computer another program can have a worker's number. */
static void reused_number(void) {
    struct wdr_run run; char dir[F_PATH], file[F_PATH], pid[32], start[WDR_START], other[64];
    new_run(&run, dir, "reused-number");
    (void)snprintf(pid, sizeof(pid), "%ld", (long)getpid());
    CHECK(!f_path(file, sizeof(file), dir, "worker-start"), "path");
    CHECK(wdr_same_process(&run, pid, file), "without a record a running process counts");
    wdr_process_start(getpid(), start);
    CHECK(!strncmp(start, pid, strlen(pid)) && start[strlen(pid)] == ' ', "the start names the process: '%s'", start);
    CHECK(!wdr_scalar(file, start) && wdr_same_process(&run, pid, file), "the same process");
    (void)snprintf(other, sizeof(other), "%s 1", pid);
    CHECK(!wdr_scalar(file, other) && !wdr_same_process(&run, pid, file), "a later process with its number is another one");
}

/* A lock is held for one append, a few milliseconds: the driver goes on soon
 * after its release, not at the end of a second. The fastest of several tries
 * counts, so a busy machine, which only adds time, does not fail the case; a
 * whole second of waiting would be in every try. */
static void prompt_after_release(void) {
    struct wdr_run run; char dir[F_PATH], owner[32], lock[F_PATH]; double best = 60; int i;
    snprintf(owner, sizeof(owner), "%ld\n", (long)getpid());
    for (i = 0; i < 6; i++) {
        double started, waited; pid_t helper; char name[32];
        snprintf(name, sizeof(name), "prompt-%d", i);
        new_run(&run, dir, name);
        hold_lock(dir, true, owner);
        CHECK(!f_path(lock, sizeof(lock), dir, ".events.lock"), "lock path");
        started = seconds();
        CHECK((helper = fork()) >= 0, "fork");
        if (helper == 0) { pause_ms(60); _exit(f_remove_tree(lock) ? 1 : 0); }
        CHECK(!wdr_event(&run, NULL, "run.after_append", ""), "event after a short append");
        waited = seconds() - started;
        CHECK(finished(helper) && waited >= 0.05, "the lock is waited for (%.2fs)", waited);
        expect_trace(dir, "1 run.after_append ", name);
        expect_released(dir, name, NULL);
        if (waited < best) best = waited;
    }
    CHECK(best < 0.8, "a lock held for 60 ms is not waited for a whole second (%.2fs)", best);
}
