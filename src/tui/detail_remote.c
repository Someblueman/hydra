#include "internal.h"
#include "remote_view.h"
/* Details of remote work: a head on another host, or a receiver-owned task.
 * Every value names its observation and age; nothing here is a liveness
 * probe, and a stale or retained observation is said to be one. */

#define REMOTE_LABEL 13

/* A labelled row whose value wraps under itself instead of being cut. */
static void remote_row(struct app *app, const char *label, const char *text, struct kt_style tone) {
    labelled_at(app, REMOTE_LABEL, label, text, tone);
}

static void remote_host_rows(struct app *app, const char *name) {
    const struct host_observation *host = host_for_name(app, name);
    char text[2048];
    if (!host) { remote_row(app, "Host", "not in the latest remote observation", KT_WARNING); return; }
    host_state_text(app, host, text, sizeof(text));
    if (strcmp(host->state, "responded")) { memmove(text + 14, text, strlen(text) + 1); memcpy(text, "disconnected; ", 14); }
    remote_row(app, "Connection", text, !strcmp(host->state, "responded") && !app->remote_stale ? KT_BASE : KT_WARNING);
    if (host->last_confirmed[0] && strcmp(host->last_confirmed, "-")) {
        epoch_age_text(host->last_confirmed, text, sizeof(text));
        remote_row(app, "Confirmed", text, KT_BASE);
    }
}

void remote_detail(struct app *app, const struct head *head) {
    char text[2048];
    const char *status = remote_head_status(app, head);
    struct kt_style tone = remote_head_tone(app, head);
    if (head->retained || !strcmp(status, "disconnected") || !strcmp(status, "stale"))
        paragraph(app, "This is the host's last observation, not its current state. Its agent may still be working; nothing here completes or stops it. r retries the host.", KT_WARNING);
    if (head_asks(head)) {
        snprintf(text, sizeof(text), "The agent %s. Answer it in %sits terminal%s%.150s",
                 !strcmp(head->waiting, "question") ? "has a question for you" : "needs your permission",
                 head->waiting_reply[0] ? "Inbox (2) or in " : "",
                 head->waiting_detail[0] ? ": " : "", head->waiting_detail);
        paragraph(app, text, KT_WARNING);
    }
    remote_row(app, "Where", head->remote_host, KT_BASE);
    remote_row(app, "Project", head->remote_project, KT_BASE);
    snprintf(text, sizeof(text), "%s%sdesired %s", status, dot(app), head->desired);
    remote_row(app, "Status", text, tone);
    remote_observation_text(app, head, text, sizeof(text));
    remote_row(app, "Observation", text, tone);
    remote_host_rows(app, head->remote_host);
    remote_row(app, "Agent", remote_agent_name(head), KT_BASE);
    remote_row(app, "Liveness", "unobserved: a remote head reports desired state, not a live process", KT_MUTED);
}

void remote_technical(struct app *app, const struct head *head) {
    char text[2048];
    style(app, TONE_STRONG); linef(app, "IDENTITY"); style(app, TONE_BASE);
    remote_row(app, "Host", head->remote_host, KT_BASE);
    remote_row(app, "Branch", head->remote_branch, KT_BASE);
    remote_row(app, "Project", head->remote_project, KT_BASE);
    snprintf(text, sizeof(text), "%s   instance: %s", head->head_id, head->instance);
    remote_row(app, "Head", text, KT_BASE);
    section(app, "LIFECYCLE");
    remote_row(app, "Desired", head->desired, KT_BASE);
    snprintf(text, sizeof(text), "%s%sage %s%s%s", head->freshness, dot(app), head->age, head->retained ? dot(app) : "", head->retained ? "retained" : "");
    remote_row(app, "Observation", text, KT_BASE);
    snprintf(text, sizeof(text), "remote observation %lds old%s", remote_age(app), app->remote_stale ? ", stale" : "");
    remote_row(app, "Source", text, KT_BASE);
}

void task_detail(struct app *app, const struct task_observation *task) {
    char text[2048], observed[64], confirmed[64];
    const char *status = task_status(app, task);
    struct kt_style tone = task_tone(app, task);
    if (strcmp(status, task->state))
        paragraph(app, "This is the receiver's last observation, not its current state; controls stay disabled until a fresh one arrives. r retries the host.", KT_WARNING);
    remote_row(app, "Where", task->host, KT_BASE);
    remote_row(app, "Workspace", task->workspace, KT_BASE);
    snprintf(text, sizeof(text), "%s%sowner %s", status, dot(app), task->owner);
    remote_row(app, "State", text, tone);
    epoch_age_text(task->receiver_observed, observed, sizeof(observed));
    epoch_age_text(task->last_confirmed, confirmed, sizeof(confirmed));
    snprintf(text, sizeof(text), "%s%sreceiver observed %s%sconfirmed %s", task->retained ? "retained; host disconnected" : task->freshness,
             dot(app), observed, dot(app), confirmed);
    remote_row(app, "Observation", text, task->retained || strcmp(task->freshness, "fresh") ? KT_WARNING : KT_BASE);
    remote_host_rows(app, task->host);
    snprintf(text, sizeof(text), "%s%s%s", task->profile, task->step_id[0] && strcmp(task->step_id, "-") ? "  step " : "", task->step_id[0] && strcmp(task->step_id, "-") ? task->step_id : "");
    remote_row(app, "Agent", text, KT_BASE);
    snprintf(text, sizeof(text), "%s%s%s", task->waiting_reason, task->waiting_detail[0] && strcmp(task->waiting_detail, "-") ? ": " : "",
             task->waiting_detail[0] && strcmp(task->waiting_detail, "-") ? task->waiting_detail : "");
    remote_row(app, "Waiting", text, strcmp(task->waiting_reason, "none") ? KT_WARNING : KT_BASE);
    remote_row(app, "Next", task->next_action, KT_BASE);
    snprintf(text, sizeof(text), "%s%sverification %s", task->result_state, dot(app), task->verification_state);
    remote_row(app, "Result", text, KT_BASE);
    snprintf(text, sizeof(text), "%s%sscope %s%srequested %s", task->cancellation, dot(app), task->cancellation_scope, dot(app), task->cancel_requested_at);
    remote_row(app, "Cancel", text, strcmp(task->cancellation, "-") ? KT_WARNING : KT_MUTED);
    section(app, "IDENTITY");
    remote_row(app, "Request", task->request_id, KT_MUTED);
    remote_row(app, "Spec", task->spec_sha256, KT_MUTED);
}
