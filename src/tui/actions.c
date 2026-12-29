#include "internal.h"
#include "actions.h"
#include "observations.h"
#include "remote_view.h"

/* Explicit actions of the hydra command. Read-only inspections and removals run with their
 * output captured so the control centre stays on screen. The command list is
 * commands.c. */

void show_result(struct app *app, const char *title, const char *text) {
    copy_text(app->result_title, sizeof(app->result_title), title);
    copy_text(app->result_text, sizeof(app->result_text), text);
    app->result_scroll = 0;
    app->result_open = true;
    app->help = false;
}

/* An action that did not finish is kept for the session with its output, so
 * it can be read again after the notice is gone (oldest dropped first). */
void action_failed(struct app *app, const char *title, const char *output) {
    struct failed_action *f;
    if (app->failed_count == FAILED_ACTIONS) {
        memmove(&app->failed[0], &app->failed[1], sizeof(app->failed[0]) * (FAILED_ACTIONS - 1U));
        app->failed_count--;
    }
    f = &app->failed[app->failed_count++];
    copy_text(f->title, sizeof(f->title), title);
    copy_text(f->output, sizeof(f->output), output && output[0] ? output : "The action produced no output.");
    f->at = time(NULL);
}

/* The output of the actions that failed this session, newest first. */
void actions_failed_show(struct app *app) {
    char text[8192] = "";
    size_t i;
    if (!app->failed_count) { toast(app, KT_TOAST_INFO, "No action has failed in this session"); return; }
    for (i = app->failed_count; i-- > 0;)
        text_append(text, sizeof(text), "== %s\n%s\n\n", app->failed[i].title, app->failed[i].output);
    show_result(app, "Your failed actions", text);
}

/* A short outcome over the frame; it never takes input. Without the loop
 * (deterministic rendering, direct calls) it is the status-line notice. */
void toast(struct app *app, enum kt_toast_kind kind, const char *text) {
    if (!app->cmds || !app->program) { copy_text(app->notice, sizeof(app->notice), text); return; }
    if (!app->toasts_ready) { kt_toasts_init(&app->toasts, TOAST_TAG); app->toasts.width = 60; app->toasts_ready = true; }
    kt_toasts_push(&app->toasts, app->cmds, kind, text);
    app->notice[0] = '\0';
}

static bool group_name(struct app *app, char *group, size_t size) {
    struct kt_textinput input;
    struct kt_field field;
    char body[160];
    kt_textinput_init(&input, group, size);
    memset(&field, 0, sizeof(field));
    field.kind = KT_FIELD_TEXT; field.label = "Group name"; field.input = &input;
    snprintf(body, sizeof(body), "Puts the %zu marked head%s in one group, so they can be followed together.",
             app->marked_count, app->marked_count == 1U ? "" : "s");
    return dialog_form_body(app, "Group marked heads", body, &field, 1) == 0 && group[0];
}

void group_marked_action(struct app *app) {
    char group[TEXT] = "", output[8192];
    char *argv[MAX_HEADS + 5U];
    size_t index, count = 0U;
    if (!group_name(app, group, sizeof(group))) return;
    argv[count++] = (char *)app->hydra;
    argv[count++] = (char *)"group";
    argv[count++] = (char *)"create";
    argv[count++] = group;
    for (index = 0U; index < app->marked_count; index++) argv[count++] = app->marked[index];
    argv[count] = NULL;
    if (run_captured(app, argv, output, sizeof(output), 30000L) == 0) {
        app->marked_count = 0U;
        toast(app, KT_TOAST_SUCCESS, "Grouped the marked heads");
        return;
    }
    action_failed(app, "Grouping the marked heads did not finish", output);
    show_result(app, "Grouping did not finish", output[0] ? output : "The command produced no output.");
}

static const char *first_line(const char *text, char *out, size_t size) {
    const char *end;
    while (*text == '\n' || *text == ' ') text++;
    end = strchr(text, '\n');
    snprintf(out, size, "%.*s", (int)(end ? end - text : (long)strlen(text)), text);
    return out;
}

struct removal {
    size_t count, removed, skipped, failed, dirty;
    bool gone[MAX_HEADS];
    char output[8192], transcript[8192];
};

/* Marked heads, or the selected head. Returns false with a notice when there is nothing to remove. */
static bool removal_targets(struct app *app, char targets[][TEXT], size_t *count) {
    struct head *selected = selected_head(app);
    size_t index;
    *count = 0U;
    if (app->marked_count) {
        for (index = 0U; index < app->marked_count && *count < MAX_HEADS; index++) copy_text(targets[(*count)++], TEXT, app->marked[index]);
        return true;
    }
    if (selected && head_remote(selected)) {
        copy_text(app->notice, sizeof(app->notice), "Remote heads are removed on their host; x interrupts the agent instead");
        return false;
    }
    if (selected) { copy_text(targets[(*count)++], TEXT, selected->branch); return true; }
    copy_text(app->notice, sizeof(app->notice), "Select a head to remove, or mark several with Space");
    return false;
}

static void removal_names(char targets[][TEXT], size_t count, char *names, size_t size) {
    size_t index;
    names[0] = '\0';
    for (index = 0U; index < count && strlen(names) < 400U; index++)
        text_append(names, size, "%s%.100s", index ? ", " : "", targets[index]);
    if (index < count) text_append(names, size, ", +%zu more", count - index);
}

static bool removal_confirmed(struct app *app, size_t count, const char *names) {
    char body[1536] = "";
    if (count == 1U)
        text_append(body, sizeof(body), "Remove %s?\n\nCloses its terminal and deletes its worktree. The branch %s is "
                    "kept. A head with uncommitted or untracked changes is refused, never forced.", names, names);
    else
        text_append(body, sizeof(body), "Remove %zu heads (%s)?\n\nCloses their terminals and deletes their worktrees. "
                    "The branches are kept. A head with uncommitted or untracked changes is refused, never forced.", count, names);
    if (dialog_confirm(app, count == 1U ? "Remove head" : "Remove heads", body, "Remove", true)) return true;
    copy_text(app->notice, sizeof(app->notice), "Removal cancelled; nothing changed");
    return false;
}

/* Remove one head through the hydra command, recording the outcome. */
static void remove_one(struct app *app, char *target, size_t index, struct removal *r) {
    const struct head *head = head_for_branch(app, target);
    char *argv[] = {(char *)app->hydra, (char *)"kill", target, (char *)"--protect-untracked", NULL};
    int status;
    if (head != NULL && app->current_session[0] != '\0' && strcmp(head->session, app->current_session) == 0) {
        text_append(r->transcript, sizeof(r->transcript), "== %s\nSkipped: this is the terminal you are using right now.\n\n", target);
        r->skipped++;
        return;
    }
    notice_set(app, "Removing %.200s (%zu of %zu)...", target, index + 1U, r->count);
    status = run_captured(app, argv, r->output, sizeof(r->output), 60000L);
    text_append(r->transcript, sizeof(r->transcript), "== %s (exit %d)\n%s\n", target, status, r->output);
    if (status == 0) { r->removed++; r->gone[index] = true; return; }
    r->failed++;
    if (strstr(r->output, "uncommitted") || strstr(r->output, "Refusing")) r->dirty++;
}

static void removal_single_notice(struct app *app, const char *target, const struct removal *r) {
    char line[TEXT];
    if (r->skipped) {
        notice_set(app, "Skipped %.120s: this is the terminal you are using", target);
        return;
    }
    first_line(r->output, line, sizeof(line));
    notice_set(app, "Removed %.120s%s%.100s", target, line[0] ? ": " : "", line);
}

static void removal_notice(struct app *app, char targets[][TEXT], const struct removal *r) {
    if (r->failed) {
        notice_set(app, "Removed %zu of %zu; %zu unsuccessful; %zu skipped%s", r->removed, r->count, r->failed, r->skipped,
                 r->dirty ? " (uncommitted changes; see output)" : " (see output)");
        return;
    }
    if (r->count == 1U) {
        removal_single_notice(app, targets[0], r);
        return;
    }
    notice_set(app, "Removed %zu head%s%s%s", r->removed, r->removed == 1U ? "" : "s",
             r->skipped ? "; skipped the current session" : "", r->skipped ? "" : "");
}

static void removal_report(struct app *app, char targets[][TEXT], const struct removal *r) {
    removal_notice(app, targets, r);
    if (r->failed) action_failed(app, app->notice, r->transcript);
    else if (app->notice[0]) { char done[TEXT]; copy_text(done, sizeof(done), app->notice); toast(app, KT_TOAST_SUCCESS, done); }
    if (r->failed) show_result(app, "REMOVAL OUTPUT", r->transcript);
    copy_text(app->result_text, sizeof(app->result_text), r->transcript);
    if (!r->failed) copy_text(app->result_title, sizeof(app->result_title), "REMOVAL OUTPUT");
}

/* When the selected head was removed, focus lands on the nearest head that
 * survives (after it, else before it) at once; the next snapshot drops the
 * removed rows. A refused or skipped head keeps its selection. */
static bool removed_target(const char *branch, char targets[][TEXT], const struct removal *r) {
    size_t i;
    for (i = 0U; i < r->count; i++) if (r->gone[i] && !strcmp(targets[i], branch)) return true;
    return false;
}

static void select_survivor(struct app *app, char targets[][TEXT], const struct removal *r) {
    size_t i, from = app->selected;
    if (app->run_row || app->task_row || from >= app->model.head_count ||
        !removed_target(app->model.heads[from].branch, targets, r)) return;
    for (i = from; i < app->model.head_count; i++)
        if (!removed_target(app->model.heads[i].branch, targets, r) && head_visible(app, &app->model.heads[i])) { app->selected = i; return; }
    for (i = from; i-- > 0U;)
        if (!removed_target(app->model.heads[i].branch, targets, r) && head_visible(app, &app->model.heads[i])) { app->selected = i; return; }
}

/* Remove marked heads, or the selected head, after an in-app confirmation.
 * The hydra command keeps its dirty-worktree refusal; the UI never adds --force. */
void remove_heads_action(struct app *app) {
    char targets[MAX_HEADS][TEXT], names[512];
    struct removal r;
    size_t index;
    memset(&r, 0, sizeof(r));
    refresh_current_session(app);
    if (!removal_targets(app, targets, &r.count)) return;
    removal_names(targets, r.count, names, sizeof(names));
    if (!removal_confirmed(app, r.count, names)) return;
    for (index = 0U; index < r.count; index++) remove_one(app, targets[index], index, &r);
    app->marked_count = 0U;
    removal_report(app, targets, &r);
    native_observations_tick(app, true);
    select_survivor(app, targets, &r);
    retarget_selection(app);
}

/* The same agent on the same host in the latest observation; NULL once it is
 * gone, or another one runs under its name. */
static const struct head *remote_head_again(const struct app *app, const struct head *h) {
    size_t i;
    for (i = 0; i < app->model.head_count; i++) {
        const struct head *now = &app->model.heads[i];
        if (!strcmp(now->remote_host, h->remote_host) && !strcmp(now->remote_project, h->remote_project) &&
            !strcmp(now->remote_branch, h->remote_branch) && !strcmp(now->instance, h->instance)) return now;
    }
    return NULL;
}

/* Whether the head confirmed in the dialog may still be interrupted: the
 * observation may have been replaced while the dialog was open. */
static bool interrupt_allowed(struct app *app, const struct head *asked) {
    const struct head *now = remote_head_again(app, asked);
    char refusal[TEXT];
    if (!now) notice_set(app, "%.100s on %.60s is no longer the agent you were asked about; nothing was sent", asked->remote_branch, asked->remote_host);
    else if (remote_action_refusal(app, now, refusal, sizeof(refusal))) copy_text(app->notice, sizeof(app->notice), refusal);
    else return true;
    return false;
}

/* Fleet interruption carries host, project and observed instance to the
 * public CLI; only a fresh observation of an answering host authorizes it. */
void fleet_action(struct app *app) {
    struct head *head = selected_head(app), asked;
    char body[512], refusal[TEXT];
    char *argv[12];
    if (head == NULL || head->remote_host[0] == '\0') return;
    if (remote_action_refusal(app, head, refusal, sizeof(refusal))) { copy_text(app->notice, sizeof(app->notice), refusal); return; }
    asked = *head;
    head = &asked;
    snprintf(body, sizeof(body), "Interrupt %.100s on %.60s?\n\nThis sends Ctrl-C to its agent; the worktree and its "
             "files stay on the host.", head->remote_branch[0] ? head->remote_branch : head->branch, head->remote_host);
    if (!dialog_confirm(app, "Interrupt remote head", body, "Interrupt", true)) {
        copy_text(app->notice, sizeof(app->notice), "Interrupt cancelled; nothing was sent");
        return;
    }
    if (!interrupt_allowed(app, head)) return;
    argv[0] = (char *)app->hydra; argv[1] = (char *)"fleet";
    argv[2] = (char *)"cancel"; argv[3] = head->remote_host;
    argv[4] = (char *)"--project"; argv[5] = head->remote_project;
    argv[6] = (char *)"--instance"; argv[7] = head->instance;
    argv[8] = (char *)"--"; argv[9] = head->remote_branch; argv[10] = NULL;
    {
        char output[4096];
        if (run_captured(app, argv, output, sizeof(output), 30000L) == 0) { toast(app, KT_TOAST_SUCCESS, "Interrupt sent to the remote head"); return; }
        action_failed(app, "Interrupting a remote head did not finish", output);
        show_result(app, "Interrupt did not finish", output[0] ? output : "The command produced no output.");
    }
}
