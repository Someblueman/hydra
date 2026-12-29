#include "internal.h"
#include "hosts.h"
#include "setup.h"
#include "setup_internal.h"

/* Remote setup controller: which CLI child runs, what its envelope leads to,
 * the actions of each setup screen (the binding table's setup.* and hosts.*
 * rows) and the keys of its modals. Mutations run only as the CLI's own
 * data.next.argv after the user approved exactly the plan it returned. */
#define SETUP_STEP_BUDGET_MS (30L * 60L * 1000L)
#define SETUP_READ_BUDGET_MS (2L * 60L * 1000L)
#define SETUP_AUTOMATIC_LIMIT 8U

void setup_argv_add(struct setup_argv *a, const char *word) {
    if (a->count + 1 < sizeof(a->argv) / sizeof(a->argv[0])) a->argv[a->count++] = (char *)word;
    a->argv[a->count] = NULL;
}

struct native_setup *native_setup_state(struct app *app) {
    if (app->setup) return app->setup;
    app->setup = calloc(1, sizeof(*app->setup));
    if (!app->setup) return NULL;
    app->setup->current = calloc(1, sizeof(struct setup_envelope));
    app->setup->incoming = calloc(1, sizeof(struct setup_envelope));
    app->setup->sweep_result = calloc(1, sizeof(struct setup_envelope));
    app->setup->held = calloc(1, sizeof(struct setup_envelope));
    app->setup->job.fd = app->setup->sweep.fd = -1;
    if (!app->setup->current || !app->setup->incoming || !app->setup->sweep_result || !app->setup->held) {
        native_setup_destroy(app);
        return NULL;
    }
    return app->setup;
}

void native_setup_destroy(struct app *app) {
    struct native_setup *s = app->setup;
    if (!s) return;
    /* Never interrupt a remote change: the child finishes and records it. */
    setup_capture_release(&s->job);
    setup_capture_release(&s->sweep);
    free(s->current); free(s->incoming); free(s->sweep_result); free(s->held);
    free(s); app->setup = NULL;
}

bool native_setup_active(const struct app *app) { return app->setup && app->setup->open; }

void setup_notice(struct native_setup *s, const char *text) { copy_text(s->notice, sizeof(s->notice), text); }

/* ---- Children ---- */

bool setup_job_start(struct native_setup *s, enum setup_job kind, const struct setup_argv *a, const char *step) {
    long budget = kind == SETUP_JOB_GUIDED || kind == SETUP_JOB_APPROVED || kind == SETUP_JOB_PROJECT ? SETUP_STEP_BUDGET_MS : SETUP_READ_BUDGET_MS;
    if (s->job.active) { setup_notice(s, "A setup step is still running; wait for its result"); return false; }
    if (!setup_capture_start(&s->job, a->argv, budget)) { setup_notice(s, "Hydra could not start the setup command"); return false; }
    s->job_kind = kind; s->job_started = time(NULL);
    copy_text(s->job_step, sizeof(s->job_step), step ? step : "");
    s->screen = SETUP_SCREEN_RUNNING; s->notice[0] = '\0'; s->scroll = 0;
    return true;
}

/* hydra remote setup NAME [DEST [--ssh-config FILE]] [--binary FILE] --json.
 * HYDRA_REMOTE_SETUP_BINARY names the unpinned helper a development build
 * provisions with (the `--binary FILE` the CLI's asset_unavailable recovery
 * asks for); release builds leave it unset and use the pinned asset. */
static void guided_run(struct app *app, struct native_setup *s, bool first) {
    struct setup_argv a = {{NULL}, 0};
    const struct setup_step *open = setup_open_step(s->current);
    const char *binary = getenv("HYDRA_REMOTE_SETUP_BINARY");
    setup_argv_add(&a, app->hydra); setup_argv_add(&a, "remote"); setup_argv_add(&a, "setup"); setup_argv_add(&a, s->name);
    if (first) {
        setup_argv_add(&a, s->destination);
        if (s->config[0]) { setup_argv_add(&a, "--ssh-config"); setup_argv_add(&a, s->config); }
    }
    if (binary && binary[0] == '/') { setup_argv_add(&a, "--binary"); setup_argv_add(&a, binary); }
    setup_argv_add(&a, "--json");
    (void)setup_job_start(s, SETUP_JOB_GUIDED, &a, first ? "host_key" : open ? open->id : "");
}

void setup_status_start(struct app *app, struct native_setup *s, enum setup_job kind) {
    struct setup_argv a = {{NULL}, 0};
    setup_argv_add(&a, app->hydra); setup_argv_add(&a, "remote"); setup_argv_add(&a, "setup"); setup_argv_add(&a, "status");
    setup_argv_add(&a, s->name); setup_argv_add(&a, "--json");
    (void)setup_job_start(s, kind, &a, kind == SETUP_JOB_RETURNED ? s->handoff_step : "");
}

/* One step's own command: hydra remote preflight|agents NAME --json. */
static bool step_start(struct app *app, struct native_setup *s, enum setup_job kind, const char *word) {
    struct setup_argv a = {{NULL}, 0};
    setup_argv_add(&a, app->hydra); setup_argv_add(&a, "remote"); setup_argv_add(&a, word); setup_argv_add(&a, s->name); setup_argv_add(&a, "--json");
    return setup_job_start(s, kind, &a, word);
}

/* Read-only views of one step. */
void setup_inspect_start(struct app *app, struct native_setup *s, const char *word) {
    (void)step_start(app, s, SETUP_JOB_INSPECT, word);
}

/* The guided preflight runs as its own command so its requirements are
 * known before setup continues. hold keeps a guided result that already
 * passed preflight, shown again once the requirements allow it. */
static void preflight_start(struct app *app, struct native_setup *s, bool hold) {
    if (hold) memcpy(s->held, s->current, sizeof(*s->held));
    s->held_valid = step_start(app, s, SETUP_JOB_PREFLIGHT, "preflight") && hold;
}

/* Continues the guided flow; an open preflight runs as its own step. */
void setup_guided_start(struct app *app, struct native_setup *s, bool first) {
    const struct setup_step *open = first ? NULL : setup_open_step(s->current);
    if (open && !strcmp(open->id, "preflight")) preflight_start(app, s, false);
    else guided_run(app, s, first);
}

/* The CLI's own next command, with argv[0] replaced by this Hydra. */
static bool next_argv(struct app *app, const struct native_setup *s, struct setup_argv *a, bool json) {
    size_t i;
    if (!setup_argv_valid(s->current, s->name)) return false;
    setup_argv_add(a, app->hydra);
    for (i = 1; i < s->current->argc; i++) if (json || strcmp(s->current->argv[i], "--json")) setup_argv_add(a, s->current->argv[i]);
    return true;
}

static void refuse(struct native_setup *s, const char *code) {
    s->current->ok = false;
    copy_text(s->current->code, sizeof(s->current->code), code);
    s->current->message[0] = s->current->recovery[0] = '\0';
    s->screen = SETUP_SCREEN_ERROR;
}

/* ---- Terminal hand-off ---- */

bool setup_handoff_prepare(struct native_setup *s) {
    size_t i;
    if (!setup_argv_valid(s->current, s->name)) return false;
    s->handoff_argc = 0;
    for (i = 0; i < s->current->argc; i++) {
        if (!strcmp(s->current->argv[i], "--json")) continue;
        copy_text(s->handoff[s->handoff_argc++], SETUP_ARG_TEXT, s->current->argv[i]);
    }
    copy_text(s->handoff_step, sizeof(s->handoff_step), s->current->next_step);
    return true;
}

void setup_handoff_start(struct app *app, struct native_setup *s) {
    struct setup_argv a = {{NULL}, 0};
    size_t i;
    if (!s->handoff_argc) { refuse(s, "refused_command"); return; }
    setup_argv_add(&a, app->hydra);
    for (i = 1; i < s->handoff_argc; i++) setup_argv_add(&a, s->handoff[i]);
    s->handoff_exit = setup_terminal_handoff(app, a.argv, s->handoff_step);
    setup_status_start(app, s, SETUP_JOB_RETURNED);
}

/* ---- Results ---- */

static void no_result(struct native_setup *s, int exit_status) {
    struct setup_envelope *e = s->incoming;
    memcpy(e, s->current, sizeof(*e));
    e->parsed = true; e->ok = false; e->complete = false; e->exit_status = exit_status;
    e->argc = e->plan_count = e->requirement_count = e->agent_count = 0;
    e->plan_cut = false;
    e->plan_sha256[0] = e->fingerprint[0] = e->next_step[0] = e->recovery[0] = '\0';
    copy_text(e->code, sizeof(e->code), "no_result");
    if (exit_status == 124) copy_text(e->message, sizeof(e->message), "The setup command did not finish before its deadline and was stopped.");
    else snprintf(e->message, sizeof(e->message), "The setup command ended with exit status %d and no readable result.", exit_status);
}

/* The agents screen starts on its recommended row while no agent on the
 * host is usable: getting one is the step that matters. Enter there only
 * asks for the installer's plan or hands over the sign-in; installing still
 * needs y on the plan. This machine's agents rank first. */
static size_t recommended_row(const struct app *app, const struct native_setup *s) {
    const struct hosts_machine *m = app->hosts ? &app->hosts->machine : NULL;
    const char *local[HOSTS_AGENTS];
    size_t i, count = 0;
    for (i = 0; m && i < m->agent_count; i++) if (m->agents[i].available) local[count++] = m->agents[i].name;
    return setup_recommended_row(s->current, local, count);
}

static void show(const struct app *app, struct native_setup *s) {
    s->screen = setup_screen_for(s->current);
    s->scroll = 0; s->typed[0] = '\0'; s->paused = false;
    s->recommended = s->screen == SETUP_SCREEN_AGENTS ? recommended_row(app, s) : 0;
    s->selected = s->recommended;
    s->modal.screen = SETUP_SCREEN_NONE; s->details = false;
    if (s->screen == SETUP_SCREEN_DONE) setup_repository_here(s->here, sizeof(s->here));
    if (s->screen == SETUP_SCREEN_HANDOFF && !setup_handoff_prepare(s)) refuse(s, "refused_command");
}

/* Continues after an approved or handed-off step finished. A bounded number
 * of automatic runs keeps a misbehaving result from looping. */
static bool automatic_continue(struct app *app, struct native_setup *s) {
    if (++s->automatic <= SETUP_AUTOMATIC_LIMIT) {
        /* The guided CLI selects no agents without a terminal, so show the
         * inventory once and let the user choose installers and sign-ins. */
        if (!strcmp(s->current->next_step, "agents") && !s->agents_offered) {
            s->agents_offered = true;
            setup_inspect_start(app, s, "agents");
        } else setup_guided_start(app, s, false);
        if (s->job.active) return true;
    } else setup_notice(s, "Setup paused; Continue setup resumes it");
    show(app, s);
    return false;
}

static const struct setup_step *find_step(const struct setup_envelope *e, const char *id) {
    size_t i;
    for (i = 0; i < e->step_count; i++) if (!strcmp(e->steps[i].id, id)) return &e->steps[i];
    return NULL;
}

/* After the terminal came back: continue only when the CLI recorded the step
 * as finished; otherwise explain what is known and offer the step again. */
/* The failure the CLI recorded for the step (steps[].error), or a code
 * inferred from how the terminal command ended. */
static void returned_failure(struct native_setup *s, const struct setup_step *step) {
    struct setup_envelope *e = s->current;
    const char *code = s->handoff_exit >= 128 ? "cancelled" : !strncmp(s->handoff_step, "sign_in:", 8) ? "sign_in_failed" : "install_failed";
    e->ok = false; e->exit_status = s->handoff_exit;
    e->recovery[0] = '\0';
    s->screen = SETUP_SCREEN_ERROR; s->scroll = 0;
    if (step && step->error_code[0]) {
        copy_text(e->code, sizeof(e->code), step->error_code);
        copy_text(e->message, sizeof(e->message), step->error_message);
        return;
    }
    copy_text(e->code, sizeof(e->code), code);
    snprintf(e->message, sizeof(e->message), "The command ended with exit status %d; the step is now %s.",
             s->handoff_exit, step ? setup_status_label(step->status) : "unrecorded");
    if (step) copy_text(e->recovery, sizeof(e->recovery), step->detail);
}

static void returned_result(struct app *app, struct native_setup *s) {
    const struct setup_step *step = find_step(s->current, s->handoff_step);
    if (!s->current->ok) { show(app, s); return; }
    if (step && setup_status_finished(step->status) && automatic_continue(app, s)) return;
    if (step && setup_status_finished(step->status)) return;
    returned_failure(s, step);
}

/* Shows the guided result kept while its preflight was checked. */
void setup_show_held(const struct app *app, struct native_setup *s) {
    struct setup_envelope *swap = s->current;
    s->current = s->held; s->held = swap; s->held_valid = false;
    show(app, s);
}

/* The guided preflight: continue unless heads could not run on the host.
 * Other warnings (curl, umask, ...) stay visible in the step list. */
static void preflight_result(struct app *app, struct native_setup *s) {
    bool held = s->held_valid;
    s->held_valid = false;
    if (s->current->ok && !setup_heads_requirement(s->current)) {
        if (held) setup_show_held(app, s);
        else guided_run(app, s, false);
        return;
    }
    show(app, s);
    s->paused = s->current->ok;
    s->held_valid = held && s->paused;
}

/* A guided run that passed preflight itself (a host key that was already
 * trusted) has not shown the requirements yet. */
static bool preflight_passed(const struct native_setup *s) {
    const struct setup_step *now = find_step(s->current, "preflight"), *before = find_step(s->incoming, "preflight");
    return now && !strcmp(now->status, "done") && !(before && setup_status_finished(before->status));
}

/* A removed record: an edit starts setup again with the form's values;
 * otherwise the flow closes to Hosts. */
static void removed_result(struct app *app, struct native_setup *s) {
    bool replacing = s->replacing;
    s->replacing = false; s->editing[0] = '\0';
    if (!s->current->ok) { show(app, s); return; }
    if (replacing) {
        memset(s->current, 0, sizeof(*s->current));
        s->agents_offered = false;
        guided_run(app, s, true);
        return;
    }
    setup_close_flow(app, s);
    notice_set(app, "Removed the setup record for %.100s; nothing on the remote changed", s->name);
}

static void job_result(struct app *app, struct native_setup *s, enum setup_job kind) {
    if (kind == SETUP_JOB_REMOVE) { removed_result(app, s); return; }
    if (kind == SETUP_JOB_REMOVE_PLAN && strcmp(s->current->plan_kind, "remove")) s->replacing = false;
    if (kind == SETUP_JOB_RETURNED) { returned_result(app, s); return; }
    if (kind == SETUP_JOB_PREFLIGHT) { preflight_result(app, s); return; }
    if (kind == SETUP_JOB_GUIDED && preflight_passed(s)) {
        preflight_start(app, s, true);
        if (s->job.active) return;
    }
    /* The last step's own result already shows the host ready. */
    if (kind == SETUP_JOB_APPROVED && s->current->ok && setup_screen_for(s->current) != SETUP_SCREEN_DONE && automatic_continue(app, s)) return;
    show(app, s);
    if (kind == SETUP_JOB_APPROVED && s->screen == SETUP_SCREEN_STEPS) setup_notice(s, "Approved step finished");
    if (kind == SETUP_JOB_SKIP && s->current->ok) setup_notice(s, "Not approved: nothing was copied to the host.");
}

/* A cancelled child's output is not a result. Steps that may have changed
 * something are followed by the recorded status (the CLI persists progress
 * before each side effect, so an in-progress step reconciles on rerun);
 * cancelled read-only checks keep the screen they started from. */
static void cancelled_finish(struct app *app, struct native_setup *s, enum setup_job kind) {
    char label[96], notice[200];
    setup_running_label(s->job_step, label, sizeof(label));
    snprintf(notice, sizeof(notice), "Cancelled: %s. Nothing further runs until you continue.", label);
    free(setup_capture_finish(&s->job, &(size_t){0}, &(int){0}));
    s->job_kind = SETUP_JOB_NONE; s->held_valid = false;
    s->replacing = false;
    if (kind != SETUP_JOB_STATUS && kind != SETUP_JOB_RETURNED && kind != SETUP_JOB_INSPECT && kind != SETUP_JOB_REMOVE_PLAN) {
        setup_status_start(app, s, SETUP_JOB_STATUS);
        if (s->job.active) { setup_notice(s, notice); return; }
    }
    if (!s->current->step_count && !s->current->parsed) {
        setup_close_flow(app, s);
        copy_text(app->notice, sizeof(app->notice), notice);
        return;
    }
    show(app, s);
    setup_notice(s, notice);
}

static void job_finish(struct app *app, struct native_setup *s) {
    struct setup_envelope *swap;
    enum setup_job kind = s->job_kind;
    size_t length;
    int exit_status;
    char *text;
    if (s->job.cancelled) { cancelled_finish(app, s, kind); return; }
    text = setup_capture_finish(&s->job, &length, &exit_status);
    if (!text || setup_envelope_parse(s->incoming, text, length, exit_status)) no_result(s, exit_status);
    free(text);
    s->job_kind = SETUP_JOB_NONE;
    swap = s->current; s->current = s->incoming; s->incoming = swap;
    job_result(app, s, kind);
    /* A host that just became ready is observed at once, not after the idle wait. */
    if (s->screen == SETUP_SCREEN_DONE) app->remote_next = 0;
    if (!s->job.active) native_setup_hosts_refresh(app);
    if (!s->open && !s->job.active && kind != SETUP_JOB_REMOVE)
        notice_set(app, s->screen == SETUP_SCREEN_DONE ? "Remote host %.100s is set up" :
                 "Remote setup for %.100s needs you: open Hosts (3) to continue", s->name);
}

void native_setup_tick(struct app *app) {
    struct native_setup *s = app->setup;
    if (!s) return;
    if (s->job.active && setup_capture_step(&s->job)) job_finish(app, s);
    native_setup_sweep_tick(app);
}

/* ---- Entry points ---- */

void native_setup_open_form(struct app *app) {
    struct native_setup *s = native_setup_state(app);
    if (!s) { copy_text(app->notice, sizeof(app->notice), "Remote setup is unavailable: out of memory"); return; }
    s->open = true;
    if (s->job.active) { s->screen = SETUP_SCREEN_RUNNING; hosts_focus_detail(app, true); return; }
    memset(s->fields, 0, sizeof(s->fields));
    s->focus = SETUP_FIELD_DESTINATION; s->problem[0] = s->notice[0] = s->editing[0] = '\0';
    s->screen = SETUP_SCREEN_FORM; s->automatic = 0; s->replacing = false;
    s->modal.screen = SETUP_SCREEN_NONE;
}

/* Edit reopens the form with the record's binding. It is offered only while
 * nothing changed the remote; submitting with the same name removes the old
 * record (after its plan is approved) and starts again. */
void native_setup_edit(struct app *app, size_t record) {
    struct native_setup *s = native_setup_state(app);
    const struct setup_record *r;
    if (!s || record >= s->record_count) return;
    r = &s->records[record];
    if (s->job.active) { copy_text(app->notice, sizeof(app->notice), "A setup step is still running; wait for its result"); return; }
    if (r->remote_changed) {
        notice_set(app, "%.100s already changed the remote, so it cannot be edited; x removes its record "
                 "and lists what stays there", r->name);
        setup_notice(s, app->notice);
        return;
    }
    native_setup_open_form(app);
    copy_text(s->fields[SETUP_FIELD_DESTINATION].text, sizeof(s->fields[0].text), r->destination);
    copy_text(s->fields[SETUP_FIELD_NAME].text, sizeof(s->fields[0].text), r->name);
    copy_text(s->fields[SETUP_FIELD_CONFIG].text, sizeof(s->fields[0].text), r->config);
    copy_text(s->editing, sizeof(s->editing), r->name);
    s->modal.screen = SETUP_SCREEN_NONE;
}

static void remove_plan_start(struct app *app, struct native_setup *s) {
    struct setup_argv a = {{NULL}, 0};
    setup_argv_add(&a, app->hydra); setup_argv_add(&a, "remote"); setup_argv_add(&a, "setup"); setup_argv_add(&a, "remove");
    setup_argv_add(&a, s->name); setup_argv_add(&a, "--json");
    memset(s->current, 0, sizeof(*s->current));
    (void)setup_job_start(s, SETUP_JOB_REMOVE_PLAN, &a, "remove_plan");
}

/* x on Hosts: the CLI's removal plan is shown first; y removes the record. */
void native_setup_remove(struct app *app, size_t record) {
    struct native_setup *s = native_setup_state(app);
    if (!s || record >= s->record_count) return;
    if (s->job.active) { copy_text(app->notice, sizeof(app->notice), "A setup step is still running; wait for its result"); return; }
    s->open = true; s->automatic = 0; s->notice[0] = '\0'; s->replacing = false; s->editing[0] = '\0';
    copy_text(s->name, sizeof(s->name), s->records[record].name);
    hosts_focus_detail(app, true);
    remove_plan_start(app, s);
}

void native_setup_resume(struct app *app, const char *name) {
    struct native_setup *s = native_setup_state(app);
    if (!s) return;
    s->open = true; s->automatic = 0; s->notice[0] = '\0';
    hosts_focus_detail(app, true);
    if (s->job.active) { s->screen = SETUP_SCREEN_RUNNING; return; }
    s->agents_offered = false;
    s->project_from[0] = s->project_to[0] = '\0';
    copy_text(s->name, sizeof(s->name), name);
    memset(s->current, 0, sizeof(*s->current));
    setup_status_start(app, s, SETUP_JOB_STATUS);
}

void setup_close_flow(struct app *app, struct native_setup *s) {
    s->open = false;
    hosts_focus_detail(app, false);
    if (s->job.active) notice_set(app, "Setup for %.100s keeps running; Hosts shows its progress", s->name);
    native_setup_hosts_refresh(app);
}

void native_setup_close(struct app *app) {
    if (app->setup && app->setup->open) setup_close_flow(app, app->setup);
}

/* ---- Actions ---- */

const struct setup_record *setup_find_record(const struct native_setup *s, const char *name) {
    size_t i;
    for (i = 0; i < s->record_count; i++) if (!strcmp(s->records[i].name, name)) return &s->records[i];
    return NULL;
}

/* A validated form: an unchanged edit continues the setup, a changed one
 * replaces its record, and a new name that already has an unfinished setup
 * asks what to do instead of failing afterwards. */
static void form_start(struct app *app, struct native_setup *s) {
    const struct setup_record *r = setup_find_record(s, s->name);
    bool edited = s->editing[0] && !strcmp(s->editing, s->name);
    hosts_focus_detail(app, true);
    if (edited && r && !strcmp(r->destination, s->destination) && !strcmp(r->config, s->config)) {
        s->editing[0] = '\0';
        native_setup_resume(app, s->name);
        return;
    }
    if (edited) { s->replacing = true; remove_plan_start(app, s); return; }
    if (r && !r->complete) {
        copy_text(s->duplicate, sizeof(s->duplicate), r->name);
        s->screen = SETUP_SCREEN_DUPLICATE; s->notice[0] = '\0';
        return;
    }
    s->editing[0] = '\0';
    memset(s->current, 0, sizeof(*s->current));
    s->agents_offered = false;
    setup_guided_start(app, s, true);
}

/* The form's fields are checked as the CLI would; a problem shows at its
 * field, which takes the focus. */
void setup_submit_form(struct app *app, struct native_setup *s) {
    struct setup_field *f = s->fields;
    const char *problem;
    char config[sizeof(s->config)];
    if (!f[SETUP_FIELD_NAME].text[0]) {
        /* The field's input edits f[NAME].text itself, which setting it clears first. */
        char name[sizeof(f[0].text)];
        setup_default_name(f[SETUP_FIELD_DESTINATION].text, name, sizeof(name));
        kt_textinput_set(&s->modal.inputs[SETUP_FIELD_NAME], name);
    }
    if ((problem = setup_destination_problem(f[SETUP_FIELD_DESTINATION].text))) s->focus = SETUP_FIELD_DESTINATION;
    else if ((problem = setup_name_problem(f[SETUP_FIELD_NAME].text))) s->focus = SETUP_FIELD_NAME;
    else if (!setup_config_expand(f[SETUP_FIELD_CONFIG].text, getenv("HOME"), config, sizeof(config))) {
        problem = "~ needs HOME set to an absolute path; enter the full path instead"; s->focus = SETUP_FIELD_CONFIG;
    } else if ((problem = setup_config_problem(config))) s->focus = SETUP_FIELD_CONFIG;
    if (problem) {
        copy_text(s->modal.fields[s->focus].error, sizeof(s->modal.fields[0].error), problem);
        kt_form_focus(&s->modal.form, (size_t)s->focus);
        return;
    }
    s->problem[0] = '\0';
    copy_text(s->destination, sizeof(s->destination), f[SETUP_FIELD_DESTINATION].text);
    copy_text(s->name, sizeof(s->name), f[SETUP_FIELD_NAME].text);
    copy_text(s->config, sizeof(s->config), config);
    form_start(app, s);
}

void setup_approve(struct app *app, struct native_setup *s) {
    struct setup_argv a = {{NULL}, 0};
    if (s->current->plan_cut) { refuse(s, "plan_too_long"); return; }
    if (setup_step_needs_terminal(s->current->next_step)) {
        if (setup_handoff_prepare(s)) setup_handoff_start(app, s);
        else refuse(s, "refused_command");
        return;
    }
    if (!next_argv(app, s, &a, true)) { refuse(s, "refused_command"); return; }
    if (!strcmp(s->current->plan_kind, "remove")) (void)setup_job_start(s, SETUP_JOB_REMOVE, &a, "remove");
    else (void)setup_job_start(s, SETUP_JOB_APPROVED, &a, s->current->next_step);
}

/* Declining a removal keeps the record: an edit returns to its form. */
void setup_decline_removal(struct app *app, struct native_setup *s) {
    if (s->replacing) {
        s->replacing = false; s->screen = SETUP_SCREEN_FORM; s->modal.screen = SETUP_SCREEN_NONE;
        snprintf(s->problem, sizeof(s->problem), "Not changed: the setup %.100s keeps its destination and SSH config", s->name);
        return;
    }
    setup_close_flow(app, s);
    notice_set(app, "Kept the setup record for %.100s; nothing was changed", s->name);
}

void setup_project_start(struct app *app, struct native_setup *s) {
    struct setup_argv a = {{NULL}, 0};
    setup_argv_add(&a, app->hydra); setup_argv_add(&a, "remote"); setup_argv_add(&a, "project"); setup_argv_add(&a, s->name);
    setup_argv_add(&a, "--from"); setup_argv_add(&a, s->project_from);
    if (s->project_to[0]) { setup_argv_add(&a, "--to"); setup_argv_add(&a, s->project_to); }
    setup_argv_add(&a, "--json");
    (void)setup_job_start(s, SETUP_JOB_PROJECT, &a, "project_plan");
}

/* Pasted text goes into the focused field; elsewhere it is ignored. */
void native_setup_paste(struct app *app, const char *bytes, size_t length) {
    struct native_setup *s = app->setup;
    struct kt_msg msg;
    if (!native_setup_modal_open(app) || s->screen == SETUP_SCREEN_PLAN) return;
    memset(&msg, 0, sizeof(msg));
    msg.type = KT_MSG_PASTE; msg.u.paste.bytes = bytes; msg.u.paste.length = length;
    setup_modal_message(app, s, &msg);
}
