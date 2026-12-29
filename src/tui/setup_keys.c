#include "internal.h"
#include "hosts.h"
#include "loop.h"
#include "setup.h"
#include "setup_internal.h"

/* Keys and forms of Remote setup. */

/* A declined project leaves the host ready without it. */
static void project_skip(struct app *app, struct native_setup *s) {
    struct setup_argv a = {{NULL}, 0};
    setup_argv_add(&a, app->hydra); setup_argv_add(&a, "remote"); setup_argv_add(&a, "project"); setup_argv_add(&a, s->name);
    setup_argv_add(&a, "--skip"); setup_argv_add(&a, "--json");
    (void)setup_job_start(s, SETUP_JOB_SKIP, &a, "project_skip");
}

static void decline(struct app *app, struct native_setup *s) {
    if (!strcmp(s->current->plan_kind, "remove")) { setup_decline_removal(app, s); return; }
    if (!strcmp(s->current->plan_kind, "project")) { project_skip(app, s); return; }
    s->screen = SETUP_SCREEN_STEPS; s->selected = 0; s->typed[0] = '\0';
    /* One footer row: short enough for the detail pane at 80 and 120 columns. */
    copy_text(s->notice, sizeof(s->notice), "Not approved: nothing was changed. Enter shows the plan again.");
}

static void step_enter(struct app *app, struct native_setup *s) {
    const struct setup_step *step;
    if (!s->selected || s->selected > s->current->step_count) { setup_guided_start(app, s, false); return; }
    step = &s->current->steps[s->selected - 1];
    if (!strcmp(step->id, "preflight")) setup_inspect_start(app, s, "preflight");
    else if (!strcmp(step->id, "agents") && setup_status_finished(step->status)) setup_inspect_start(app, s, "agents");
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
    setup_handoff_start(app, s);
}

static void agents_enter(struct app *app, struct native_setup *s) {
    struct setup_argv a = {{NULL}, 0};
    char step[80];
    const struct setup_choice *c;
    if (!s->selected || s->selected > s->current->choice_count) { setup_guided_start(app, s, false); return; }
    c = &s->current->choices[s->selected - 1];
    if (!c->install) { choice_sign_in(app, s, c->agent); return; }
    setup_argv_add(&a, app->hydra); setup_argv_add(&a, "remote"); setup_argv_add(&a, "install-agent"); setup_argv_add(&a, s->name);
    setup_argv_add(&a, "--agent"); setup_argv_add(&a, c->agent); setup_argv_add(&a, "--json");
    snprintf(step, sizeof(step), "install_agent:%.63s", c->agent);
    (void)setup_job_start(s, SETUP_JOB_CHOICE, &a, step);
}

static bool retry_sign_in(struct native_setup *s) {
    if (!strncmp(s->current->next_step, "sign_in:", 8) && setup_handoff_prepare(s)) return true;
    return !strncmp(s->handoff_step, "sign_in:", 8) && s->handoff_argc;
}

static void error_enter(struct app *app, struct native_setup *s) {
    struct setup_explanation x;
    setup_explain(s->current->code, &x);
    if (!x.action) { setup_notice(s, "There is nothing to retry from here; Esc goes back"); return; }
    if (!strcmp(s->current->code, "no_result")) { setup_status_start(app, s, SETUP_JOB_STATUS); return; }
    if (!strcmp(s->current->code, "project_exists") || !strcmp(s->current->code, "project_invalid")) { setup_project_ask(app, s); return; }
    if (!strncmp(s->current->code, "project_", 8) && s->project_from[0]) { setup_project_start(app, s); return; }
    if (!strncmp(s->current->code, "sign_in", 7) && retry_sign_in(s)) { setup_handoff_start(app, s); return; }
    setup_guided_start(app, s, false);
}

/* Enter on requirements: after a pause, continue anyway (showing the kept
 * result when there is one); otherwise check again or continue. */
static void preflight_enter(struct app *app, struct native_setup *s) {
    if (s->paused && s->held_valid) { setup_show_held(app, s); return; }
    setup_guided_start(app, s, false);
}

void setup_done_follow(struct app *app, struct native_setup *s) {
    char name[sizeof(s->name)];
    copy_text(name, sizeof(name), s->name);
    setup_close_flow(app, s);
    app->remote_next = 0;
    hosts_follow(app, name);
}

static void enter(struct app *app, struct native_setup *s) {
    switch (s->screen) {
        case SETUP_SCREEN_STEPS: step_enter(app, s); break;
        case SETUP_SCREEN_AGENTS: agents_enter(app, s); break;
        case SETUP_SCREEN_HANDOFF: setup_handoff_start(app, s); break;
        case SETUP_SCREEN_PREFLIGHT: preflight_enter(app, s); break;
        case SETUP_SCREEN_ERROR: error_enter(app, s); break;
        case SETUP_SCREEN_DONE: setup_done_enter(app, s); break;
        case SETUP_SCREEN_DUPLICATE: native_setup_resume(app, s->duplicate); break;
        case SETUP_SCREEN_RUNNING: break;
        default: setup_guided_start(app, s, false); break;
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
            setup_close_flow(app, s); return;
        default: break;
    }
    if (!s->current->step_count) { setup_close_flow(app, s); return; }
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
    r = setup_find_record(s, s->name);
    return r && !r->complete && !r->remote_changed ? r : NULL;
}

/* e edits or x removes the unfinished setup the form's name belongs to. */
static void duplicate_key(struct app *app, struct native_setup *s, enum key_action action) {
    const struct setup_record *r = setup_find_record(s, s->duplicate);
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
    case KEY_SETUP_BACKGROUND: if (running(s)) setup_close_flow(app, s); break;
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
    if (result == KT_FORM_SUBMITTED) setup_submit_form(app, s);
    else if (result == KT_FORM_CANCELLED) back(app, s);
}

/* The key is trusted only by typing yes and Enter; anything else is refused
 * at the field and runs nothing. */
static void trust_event(struct app *app, struct native_setup *s, const struct kt_msg *msg) {
    enum kt_form_result result = kt_form_update(&s->modal.form, msg, app->cmds);
    if (result == KT_FORM_SUBMITTED && !strcmp(s->typed, "yes")) setup_approve(app, s);
    else if (result == KT_FORM_SUBMITTED || result == KT_FORM_INVALID)
        setup_notice(s, "Type yes (the whole word) to trust this key, or press Esc to decline");
    else if (result == KT_FORM_CANCELLED) decline(app, s);
}

/* y approves exactly this plan and n or Esc declines; Enter never answers. */
static void plan_event(struct app *app, struct native_setup *s, const struct kt_msg *msg) {
    enum kt_confirm_result result = kt_confirm_update(&s->modal.question, msg, app->cmds);
    bool removal = !strcmp(s->current->plan_kind, "remove");
    s->scroll = s->modal.question.scroll;
    if (result == KT_CONFIRM_ACCEPTED) setup_approve(app, s);
    else if (result == KT_CONFIRM_CANCELLED) decline(app, s);
    else if (msg->type == KT_MSG_KEY && (msg->u.event.key == KT_KEY_ENTER || msg->u.event.key == ' '))
        setup_notice(s, removal ? "Press y to remove the record, or n / Esc to keep it"
                                : "Press y to approve this exact plan, or n / Esc to decline");
}

void setup_modal_message(struct app *app, struct native_setup *s, const struct kt_msg *msg) {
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
        setup_modal_message(app, s, &msg);
        key.mods = 0; key.bytes[0] = e->bytes[1]; key.length = 1;
        if (app->running) input_event(app, &key);
        return;
    }
    if (kt_event_is(e, 'j', KT_MOD_CTRL)) { msg.u.event.key = KT_KEY_ENTER; msg.u.event.mods = 0; }
    setup_modal_message(app, s, &msg);
}
