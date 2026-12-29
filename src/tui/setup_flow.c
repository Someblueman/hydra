#include "internal.h"
#include "hosts.h"
#include "loop.h"
#include "setup.h"
#include "setup_flow.h"
/* Remote setup controller: which CLI child runs, what its envelope leads to,
 * the actions of each setup screen (the binding table's setup.* and hosts.*
 * rows) and the keys of its modals. Mutations run only as the CLI's own
 * data.next.argv after the user approved exactly the plan it returned. */
#define SETUP_STEP_BUDGET_MS (30L * 60L * 1000L)
#define SETUP_READ_BUDGET_MS (2L * 60L * 1000L)
#define SETUP_AUTOMATIC_LIMIT 8U

struct setup_argv { char *argv[SETUP_ARG_MAX + 8]; size_t count; };

static void argv_add(struct setup_argv *a, const char *word) {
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

static void setup_notice(struct native_setup *s, const char *text) { copy_text(s->notice, sizeof(s->notice), text); }
static void close_flow(struct app *app, struct native_setup *s);

/* ---- Children ---- */

static bool job_start(struct native_setup *s, enum setup_job kind, const struct setup_argv *a, const char *step) {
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
    argv_add(&a, app->hydra); argv_add(&a, "remote"); argv_add(&a, "setup"); argv_add(&a, s->name);
    if (first) {
        argv_add(&a, s->destination);
        if (s->config[0]) { argv_add(&a, "--ssh-config"); argv_add(&a, s->config); }
    }
    if (binary && binary[0] == '/') { argv_add(&a, "--binary"); argv_add(&a, binary); }
    argv_add(&a, "--json");
    (void)job_start(s, SETUP_JOB_GUIDED, &a, first ? "host_key" : open ? open->id : "");
}

static void status_start(struct app *app, struct native_setup *s, enum setup_job kind) {
    struct setup_argv a = {{NULL}, 0};
    argv_add(&a, app->hydra); argv_add(&a, "remote"); argv_add(&a, "setup"); argv_add(&a, "status");
    argv_add(&a, s->name); argv_add(&a, "--json");
    (void)job_start(s, kind, &a, kind == SETUP_JOB_RETURNED ? s->handoff_step : "");
}

/* One step's own command: hydra remote preflight|agents NAME --json. */
static bool step_start(struct app *app, struct native_setup *s, enum setup_job kind, const char *word) {
    struct setup_argv a = {{NULL}, 0};
    argv_add(&a, app->hydra); argv_add(&a, "remote"); argv_add(&a, word); argv_add(&a, s->name); argv_add(&a, "--json");
    return job_start(s, kind, &a, word);
}

/* Read-only views of one step. */
static void inspect_start(struct app *app, struct native_setup *s, const char *word) {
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
static void guided_start(struct app *app, struct native_setup *s, bool first) {
    const struct setup_step *open = first ? NULL : setup_open_step(s->current);
    if (open && !strcmp(open->id, "preflight")) preflight_start(app, s, false);
    else guided_run(app, s, first);
}

/* The CLI's own next command, with argv[0] replaced by this Hydra. */
static bool next_argv(struct app *app, const struct native_setup *s, struct setup_argv *a, bool json) {
    size_t i;
    if (!setup_argv_valid(s->current, s->name)) return false;
    argv_add(a, app->hydra);
    for (i = 1; i < s->current->argc; i++) if (json || strcmp(s->current->argv[i], "--json")) argv_add(a, s->current->argv[i]);
    return true;
}

static void refuse(struct native_setup *s, const char *code) {
    s->current->ok = false;
    copy_text(s->current->code, sizeof(s->current->code), code);
    s->current->message[0] = s->current->recovery[0] = '\0';
    s->screen = SETUP_SCREEN_ERROR;
}

/* ---- Terminal hand-off ---- */

static bool handoff_prepare(struct native_setup *s) {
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

static void handoff_start(struct app *app, struct native_setup *s) {
    struct setup_argv a = {{NULL}, 0};
    size_t i;
    if (!s->handoff_argc) { refuse(s, "refused_command"); return; }
    argv_add(&a, app->hydra);
    for (i = 1; i < s->handoff_argc; i++) argv_add(&a, s->handoff[i]);
    s->handoff_exit = setup_terminal_handoff(app, a.argv, s->handoff_step);
    status_start(app, s, SETUP_JOB_RETURNED);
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
    if (s->screen == SETUP_SCREEN_HANDOFF && !handoff_prepare(s)) refuse(s, "refused_command");
}

/* Continues after an approved or handed-off step finished. A bounded number
 * of automatic runs keeps a misbehaving result from looping. */
static bool automatic_continue(struct app *app, struct native_setup *s) {
    if (++s->automatic <= SETUP_AUTOMATIC_LIMIT) {
        /* The guided CLI selects no agents without a terminal, so show the
         * inventory once and let the user choose installers and sign-ins. */
        if (!strcmp(s->current->next_step, "agents") && !s->agents_offered) {
            s->agents_offered = true;
            inspect_start(app, s, "agents");
        } else guided_start(app, s, false);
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
static void show_held(const struct app *app, struct native_setup *s) {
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
        if (held) show_held(app, s);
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
    close_flow(app, s);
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
        status_start(app, s, SETUP_JOB_STATUS);
        if (s->job.active) { setup_notice(s, notice); return; }
    }
    if (!s->current->step_count && !s->current->parsed) {
        close_flow(app, s);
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
    argv_add(&a, app->hydra); argv_add(&a, "remote"); argv_add(&a, "setup"); argv_add(&a, "remove");
    argv_add(&a, s->name); argv_add(&a, "--json");
    memset(s->current, 0, sizeof(*s->current));
    (void)job_start(s, SETUP_JOB_REMOVE_PLAN, &a, "remove_plan");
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
    status_start(app, s, SETUP_JOB_STATUS);
}

static void close_flow(struct app *app, struct native_setup *s) {
    s->open = false;
    hosts_focus_detail(app, false);
    if (s->job.active) notice_set(app, "Setup for %.100s keeps running; Hosts shows its progress", s->name);
    native_setup_hosts_refresh(app);
}

void native_setup_close(struct app *app) {
    if (app->setup && app->setup->open) close_flow(app, app->setup);
}

/* ---- Actions ---- */

static const struct setup_record *find_record(const struct native_setup *s, const char *name) {
    size_t i;
    for (i = 0; i < s->record_count; i++) if (!strcmp(s->records[i].name, name)) return &s->records[i];
    return NULL;
}

/* A validated form: an unchanged edit continues the setup, a changed one
 * replaces its record, and a new name that already has an unfinished setup
 * asks what to do instead of failing afterwards. */
static void form_start(struct app *app, struct native_setup *s) {
    const struct setup_record *r = find_record(s, s->name);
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
    guided_start(app, s, true);
}

/* The form's fields are checked as the CLI would; a problem shows at its
 * field, which takes the focus. */
static void submit_form(struct app *app, struct native_setup *s) {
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

static void approve(struct app *app, struct native_setup *s) {
    struct setup_argv a = {{NULL}, 0};
    if (s->current->plan_cut) { refuse(s, "plan_too_long"); return; }
    if (setup_step_needs_terminal(s->current->next_step)) {
        if (handoff_prepare(s)) handoff_start(app, s);
        else refuse(s, "refused_command");
        return;
    }
    if (!next_argv(app, s, &a, true)) { refuse(s, "refused_command"); return; }
    if (!strcmp(s->current->plan_kind, "remove")) (void)job_start(s, SETUP_JOB_REMOVE, &a, "remove");
    else (void)job_start(s, SETUP_JOB_APPROVED, &a, s->current->next_step);
}

/* Declining a removal keeps the record: an edit returns to its form. */
static void decline_removal(struct app *app, struct native_setup *s) {
    if (s->replacing) {
        s->replacing = false; s->screen = SETUP_SCREEN_FORM; s->modal.screen = SETUP_SCREEN_NONE;
        snprintf(s->problem, sizeof(s->problem), "Not changed: the setup %.100s keeps its destination and SSH config", s->name);
        return;
    }
    close_flow(app, s);
    notice_set(app, "Kept the setup record for %.100s; nothing was changed", s->name);
}

void setup_project_start(struct app *app, struct native_setup *s) {
    struct setup_argv a = {{NULL}, 0};
    argv_add(&a, app->hydra); argv_add(&a, "remote"); argv_add(&a, "project"); argv_add(&a, s->name);
    argv_add(&a, "--from"); argv_add(&a, s->project_from);
    if (s->project_to[0]) { argv_add(&a, "--to"); argv_add(&a, s->project_to); }
    argv_add(&a, "--json");
    (void)job_start(s, SETUP_JOB_PROJECT, &a, "project_plan");
}

/* A declined project leaves the host ready without it. */
static void project_skip(struct app *app, struct native_setup *s) {
    struct setup_argv a = {{NULL}, 0};
    argv_add(&a, app->hydra); argv_add(&a, "remote"); argv_add(&a, "project"); argv_add(&a, s->name);
    argv_add(&a, "--skip"); argv_add(&a, "--json");
    (void)job_start(s, SETUP_JOB_SKIP, &a, "project_skip");
}

static void decline(struct app *app, struct native_setup *s) {
    if (!strcmp(s->current->plan_kind, "remove")) { decline_removal(app, s); return; }
    if (!strcmp(s->current->plan_kind, "project")) { project_skip(app, s); return; }
    s->screen = SETUP_SCREEN_STEPS; s->selected = 0; s->typed[0] = '\0';
    /* One footer row: short enough for the detail pane at 80 and 120 columns. */
    copy_text(s->notice, sizeof(s->notice), "Not approved: nothing was changed. Enter shows the plan again.");
}

static void step_enter(struct app *app, struct native_setup *s) {
    const struct setup_step *step;
    if (!s->selected || s->selected > s->current->step_count) { guided_start(app, s, false); return; }
    step = &s->current->steps[s->selected - 1];
    if (!strcmp(step->id, "preflight")) inspect_start(app, s, "preflight");
    else if (!strcmp(step->id, "agents") && setup_status_finished(step->status)) inspect_start(app, s, "agents");
    else setup_notice(s, "Continue setup (the first row) runs the next step");
}

/* Agents screen: row 0 continues setup; row n is data.choices[n - 1]. A
 * missing agent runs `install-agent NAME --agent A --json`, which only
 * selects it and returns the installer plan for review; an installed one
 * hands the terminal to `remote sign-in NAME --agent A`. */
static void choice_sign_in(struct app *app, struct native_setup *s, const char *agent) {
    const char *const words[] = {"hydra", "remote", "sign-in", s->name, "--agent", agent};
    size_t i;
    for (i = 0; i < sizeof(words) / sizeof(words[0]); i++) copy_text(s->handoff[i], SETUP_ARG_TEXT, words[i]);
    s->handoff_argc = sizeof(words) / sizeof(words[0]);
    snprintf(s->handoff_step, sizeof(s->handoff_step), "sign_in:%.63s", agent);
    handoff_start(app, s);
}

static void agents_enter(struct app *app, struct native_setup *s) {
    struct setup_argv a = {{NULL}, 0};
    char step[80];
    const struct setup_choice *c;
    if (!s->selected || s->selected > s->current->choice_count) { guided_start(app, s, false); return; }
    c = &s->current->choices[s->selected - 1];
    if (!c->install) { choice_sign_in(app, s, c->agent); return; }
    argv_add(&a, app->hydra); argv_add(&a, "remote"); argv_add(&a, "install-agent"); argv_add(&a, s->name);
    argv_add(&a, "--agent"); argv_add(&a, c->agent); argv_add(&a, "--json");
    snprintf(step, sizeof(step), "install_agent:%.63s", c->agent);
    (void)job_start(s, SETUP_JOB_CHOICE, &a, step);
}

static bool retry_sign_in(struct native_setup *s) {
    if (!strncmp(s->current->next_step, "sign_in:", 8) && handoff_prepare(s)) return true;
    return !strncmp(s->handoff_step, "sign_in:", 8) && s->handoff_argc;
}

static void error_enter(struct app *app, struct native_setup *s) {
    struct setup_explanation x;
    setup_explain(s->current->code, &x);
    if (!x.action) { setup_notice(s, "There is nothing to retry from here; Esc goes back"); return; }
    if (!strcmp(s->current->code, "no_result")) { status_start(app, s, SETUP_JOB_STATUS); return; }
    if (!strcmp(s->current->code, "project_exists") || !strcmp(s->current->code, "project_invalid")) { setup_project_ask(app, s); return; }
    if (!strncmp(s->current->code, "project_", 8) && s->project_from[0]) { setup_project_start(app, s); return; }
    if (!strncmp(s->current->code, "sign_in", 7) && retry_sign_in(s)) { handoff_start(app, s); return; }
    guided_start(app, s, false);
}

/* Enter on requirements: after a pause, continue anyway (showing the kept
 * result when there is one); otherwise check again or continue. */
static void preflight_enter(struct app *app, struct native_setup *s) {
    if (s->paused && s->held_valid) { show_held(app, s); return; }
    guided_start(app, s, false);
}

void setup_done_follow(struct app *app, struct native_setup *s) {
    char name[sizeof(s->name)];
    copy_text(name, sizeof(name), s->name);
    close_flow(app, s);
    app->remote_next = 0;
    hosts_follow(app, name);
}

static void enter(struct app *app, struct native_setup *s) {
    switch (s->screen) {
        case SETUP_SCREEN_STEPS: step_enter(app, s); break;
        case SETUP_SCREEN_AGENTS: agents_enter(app, s); break;
        case SETUP_SCREEN_HANDOFF: handoff_start(app, s); break;
        case SETUP_SCREEN_PREFLIGHT: preflight_enter(app, s); break;
        case SETUP_SCREEN_ERROR: error_enter(app, s); break;
        case SETUP_SCREEN_DONE: setup_done_enter(app, s); break;
        case SETUP_SCREEN_DUPLICATE: native_setup_resume(app, s->duplicate); break;
        case SETUP_SCREEN_RUNNING: break;
        default: guided_start(app, s, false); break;
    }
}

/* c on a running step: stop it; its result is replaced by the recorded
 * status (cancelled_finish). */
static void cancel_job(struct native_setup *s) {
    char label[96], notice[160];
    if (!s->job.active) return;
    setup_capture_cancel(&s->job);
    setup_running_label(s->job_step, label, sizeof(label));
    snprintf(notice, sizeof(notice), "Cancelling: %s...", label);
    setup_notice(s, notice);
}

/* Esc: a modal declines, the duplicate screen returns to its form, a
 * running step keeps running while focus goes back to the list (Esc never
 * stops a step; c does), and a step's own screen returns to the steps. */
static void back(struct app *app, struct native_setup *s) {
    switch (s->screen) {
        case SETUP_SCREEN_TRUST_KEY: case SETUP_SCREEN_PLAN: decline(app, s); return;
        case SETUP_SCREEN_DUPLICATE:
            s->screen = SETUP_SCREEN_FORM; s->focus = SETUP_FIELD_NAME; s->modal.screen = SETUP_SCREEN_NONE; return;
        case SETUP_SCREEN_FORM: case SETUP_SCREEN_STEPS: case SETUP_SCREEN_DONE: case SETUP_SCREEN_RUNNING:
            close_flow(app, s); return;
        default: break;
    }
    if (!s->current->step_count) { close_flow(app, s); return; }
    /* A project that could not be put on a ready host leaves it ready. */
    s->screen = setup_open_step(s->current) ? SETUP_SCREEN_STEPS : SETUP_SCREEN_DONE;
    s->selected = 0; s->scroll = 0;
}

/* ---- Actions of the binding table ---- */

/* The last row the arrows choose on this screen; false where they scroll. */
static bool last_choice(const struct native_setup *s, size_t *last) {
    switch (s->screen) {
    case SETUP_SCREEN_STEPS: *last = s->current->step_count; return true;
    case SETUP_SCREEN_AGENTS: *last = s->current->choice_count; return true;
    case SETUP_SCREEN_DONE: *last = SETUP_DONE_CHOICES - 1; return true;
    default: return false;
    }
}

static void move(struct native_setup *s, int direction) {
    size_t last;
    if (last_choice(s, &last)) {
        if (s->screen == SETUP_SCREEN_DONE) s->notice[0] = '\0';
        if (direction < 0 && s->selected) s->selected--;
        else if (direction > 0 && s->selected < last) s->selected++;
        return;
    }
    if (direction < 0 && s->scroll) s->scroll--;
    else if (direction > 0 && s->scroll < s->scroll_limit) s->scroll++;
}

static void page(struct app *app, struct native_setup *s, int direction) {
    int rows = app->rows > 12 ? app->rows / 2 : 6;
    if (s->screen == SETUP_SCREEN_AGENTS || s->screen == SETUP_SCREEN_DONE) {
        /* Arrows choose an action here; pages scroll what is below. */
        while (rows-- > 0) {
            if (direction < 0 && s->scroll) s->scroll--;
            else if (direction > 0 && s->scroll < s->scroll_limit) s->scroll++;
        }
        return;
    }
    while (rows-- > 0) move(s, direction);
}

const struct setup_record *setup_fixable_record(const struct native_setup *s) {
    static const char *const codes[] = {"offline", "authentication_failed", "timeout", "ssh_config_invalid"};
    const struct setup_record *r;
    size_t i;
    if (s->screen != SETUP_SCREEN_ERROR || s->job.active) return NULL;
    for (i = 0; i < sizeof(codes) / sizeof(codes[0]) && strcmp(codes[i], s->current->code); i++) { }
    if (i == sizeof(codes) / sizeof(codes[0])) return NULL;
    r = find_record(s, s->name);
    return r && !r->complete && !r->remote_changed ? r : NULL;
}

/* e edits or x removes the unfinished setup the form's name belongs to. */
static void duplicate_key(struct app *app, struct native_setup *s, enum key_action action) {
    const struct setup_record *r = find_record(s, s->duplicate);
    if (!r) { s->screen = SETUP_SCREEN_FORM; s->modal.screen = SETUP_SCREEN_NONE; return; }
    if (action == KEY_HOSTS_EDIT) native_setup_edit(app, (size_t)(r - s->records));
    else native_setup_remove(app, (size_t)(r - s->records));
}

static bool running(const struct native_setup *s) {
    return s->screen == SETUP_SCREEN_RUNNING && s->job.active && !s->job.cancelled;
}

bool native_setup_applies(const struct app *app, enum key_action action) {
    const struct native_setup *s = app->setup;
    struct setup_explanation x;
    if (!s || !s->open || native_setup_modal_open(app)) return false;
    switch (action) {
    case KEY_SETUP_CONTINUE:
        if (s->screen == SETUP_SCREEN_ERROR) { setup_explain(s->current->code, &x); return x.action != NULL; }
        return s->screen != SETUP_SCREEN_RUNNING;
    case KEY_SETUP_CANCEL: case KEY_SETUP_BACKGROUND: return running(s);
    case KEY_SETUP_DETAILS: return s->screen == SETUP_SCREEN_DONE;
    case KEY_HOSTS_EDIT: return s->screen == SETUP_SCREEN_DUPLICATE || setup_fixable_record(s);
    case KEY_HOSTS_REMOVE: return s->screen == SETUP_SCREEN_DUPLICATE;
    default: return true;
    }
}

void native_setup_perform(struct app *app, enum key_action action) {
    struct native_setup *s = app->setup;
    if (!s || !s->open) return;
    s->automatic = 0;
    switch (action) {
    case KEY_SETUP_UP: case KEY_SETUP_DOWN: move(s, action == KEY_SETUP_UP ? -1 : 1); break;
    case KEY_SETUP_PAGE_UP: case KEY_SETUP_PAGE_DOWN: page(app, s, action == KEY_SETUP_PAGE_UP ? -1 : 1); break;
    case KEY_SETUP_CONTINUE: enter(app, s); break;
    case KEY_SETUP_CANCEL: if (running(s)) cancel_job(s); break;
    case KEY_SETUP_BACKGROUND: if (running(s)) close_flow(app, s); break;
    case KEY_SETUP_DETAILS: s->details = !s->details; s->scroll = 0; break;
    case KEY_HOSTS_EDIT: case KEY_HOSTS_REMOVE:
        if (s->screen == SETUP_SCREEN_DUPLICATE) duplicate_key(app, s, action);
        else if (action == KEY_HOSTS_EDIT && setup_fixable_record(s)) native_setup_edit(app, (size_t)(setup_fixable_record(s) - s->records));
        break;
    case KEY_BACK: back(app, s); break;
    default: break;
    }
}

/* What Enter does on each screen, as its footer names it. */
static const char *continue_label(const struct native_setup *s) {
    static const char *const done_labels[] = {"put it there", "start a task", "show in Work"};
    static char action[96];
    struct setup_explanation x;
    switch (s->screen) {
    case SETUP_SCREEN_STEPS: return s->selected ? "inspect" : "continue";
    case SETUP_SCREEN_KEY_CHANGED: return "check again";
    case SETUP_SCREEN_PREFLIGHT: return s->paused ? "continue anyway" : setup_preflight_blocked(s->current) ? "check again" : "continue";
    case SETUP_SCREEN_AGENTS: return "run";
    case SETUP_SCREEN_UNKNOWN: return "reconcile";
    case SETUP_SCREEN_HANDOFF: return "hand over";
    case SETUP_SCREEN_DONE: return done_labels[setup_done_choice(s->current, s->selected)];
    case SETUP_SCREEN_DUPLICATE: return "continue that setup";
    case SETUP_SCREEN_ERROR:
        setup_explain(s->current->code, &x);
        copy_text(action, sizeof(action), x.action && !strncmp(x.action, "Enter ", 6) ? x.action + 6 : "retry");
        return action;
    default: return "continue";
    }
}

const char *native_setup_label(const struct app *app, enum key_action action) {
    const struct native_setup *s = app->setup;
    if (!s) return action == KEY_SETUP_CONTINUE ? "continue" : "select";
    if (action == KEY_SETUP_CONTINUE) return continue_label(s);
    return last_choice(s, &(size_t){0}) ? "select" : "scroll";
}

/* ---- The modals' keys ---- */

/* Enter moves through the fields like Tab; only the last field starts setup. */
static void form_event(struct app *app, struct native_setup *s, const struct kt_msg *msg) {
    struct kt_form *form = &s->modal.form;
    enum kt_form_result result;
    if (msg->type == KT_MSG_KEY && kt_event_is(&msg->u.event, KT_KEY_ENTER, 0) && form->focus + 1 < form->count) {
        kt_form_focus(form, form->focus + 1);
        s->focus = (int)form->focus;
        return;
    }
    result = kt_form_update(form, msg, app->cmds);
    s->focus = (int)form->focus;
    if (result == KT_FORM_SUBMITTED) submit_form(app, s);
    else if (result == KT_FORM_CANCELLED) back(app, s);
}

/* The key is trusted only by typing yes and Enter; anything else is refused
 * at the field and runs nothing. */
static void trust_event(struct app *app, struct native_setup *s, const struct kt_msg *msg) {
    enum kt_form_result result = kt_form_update(&s->modal.form, msg, app->cmds);
    if (result == KT_FORM_SUBMITTED && !strcmp(s->typed, "yes")) approve(app, s);
    else if (result == KT_FORM_SUBMITTED || result == KT_FORM_INVALID)
        setup_notice(s, "Type yes (the whole word) to trust this key, or press Esc to decline");
    else if (result == KT_FORM_CANCELLED) decline(app, s);
}

/* y approves exactly this plan and n or Esc declines; Enter never answers. */
static void plan_event(struct app *app, struct native_setup *s, const struct kt_msg *msg) {
    enum kt_confirm_result result = kt_confirm_update(&s->modal.question, msg, app->cmds);
    bool removal = !strcmp(s->current->plan_kind, "remove");
    s->scroll = s->modal.question.scroll;
    if (result == KT_CONFIRM_ACCEPTED) approve(app, s);
    else if (result == KT_CONFIRM_CANCELLED) decline(app, s);
    else if (msg->type == KT_MSG_KEY && (msg->u.event.key == KT_KEY_ENTER || msg->u.event.key == ' '))
        setup_notice(s, removal ? "Press y to remove the record, or n / Esc to keep it"
                                : "Press y to approve this exact plan, or n / Esc to decline");
}

static void modal_message(struct app *app, struct native_setup *s, const struct kt_msg *msg) {
    s->automatic = 0;
    setup_modal_sync(app, s);
    if (s->screen == SETUP_SCREEN_FORM) form_event(app, s, msg);
    else if (s->screen == SETUP_SCREEN_TRUST_KEY) trust_event(app, s, msg);
    else plan_event(app, s, msg);
}

/* Keys and the mouse while a setup modal is open. Escape and a key typed in
 * quick succession arrive as that key with Alt: Escape acts here, then the
 * key goes wherever it belongs now. A line feed is Enter. */
void native_setup_event(struct app *app, const struct kt_event *e) {
    struct native_setup *s = app->setup;
    struct kt_msg msg;
    if (!native_setup_modal_open(app)) return;
    memset(&msg, 0, sizeof(msg));
    msg.type = e->type == KT_MOUSE ? KT_MSG_MOUSE : KT_MSG_KEY;
    msg.u.event = *e;
    if (e->type == KT_KEY && e->mods == KT_MOD_ALT && e->length == 2 && e->bytes[0] == '\033' && e->key < KT_KEY_UP) {
        struct kt_event key = *e;
        msg.u.event.key = KT_KEY_ESCAPE; msg.u.event.mods = 0; msg.u.event.length = 1;
        modal_message(app, s, &msg);
        key.mods = 0; key.bytes[0] = e->bytes[1]; key.length = 1;
        if (app->running) input_event(app, &key);
        return;
    }
    if (kt_event_is(e, 'j', KT_MOD_CTRL)) { msg.u.event.key = KT_KEY_ENTER; msg.u.event.mods = 0; }
    modal_message(app, s, &msg);
}

/* Pasted text goes into the focused field; elsewhere it is ignored. */
void native_setup_paste(struct app *app, const char *bytes, size_t length) {
    struct native_setup *s = app->setup;
    struct kt_msg msg;
    if (!native_setup_modal_open(app) || s->screen == SETUP_SCREEN_PLAN) return;
    memset(&msg, 0, sizeof(msg));
    msg.type = KT_MSG_PASTE; msg.u.paste.bytes = bytes; msg.u.paste.length = length;
    modal_message(app, s, &msg);
}
