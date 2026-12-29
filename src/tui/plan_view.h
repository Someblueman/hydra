#ifndef HYDRA_TUI_PLAN_VIEW_H
#define HYDRA_TUI_PLAN_VIEW_H
#include "internal.h"
#include "capture.h"

/* The plan that is open: reading, validating, launching and deciding on it (plan_*.c). */

#define NATIVE_PLAN_LIMIT (256U*1024U)
#define NATIVE_PLAN_TEXT (1024U*1024U)
/* RETURNED: the user requested changes to this exact draft; it cannot be
 * validated or executed until the agent publishes a different draft. */
enum native_plan_state { PLAN_DRAFT, PLAN_VALIDATING, PLAN_INVALID, PLAN_READY, PLAN_UNAVAILABLE, PLAN_RETURNED };
#define NATIVE_PLAN_NOTICES 24
struct native_plan {
    char path[4096], policy[4096], directory[4096], compiled[4096];
    char digest[65], objective[4096], proposal_head[TEXT];
    unsigned revision, compilation;
    enum native_plan_state state;
    struct native_capture job;
    struct native_capture launch_job;
    pid_t owner_pid;
    char launched_digest[65], launched_run[65], launch_state[32];
    /* Why a launch ended without a run, as the launch owner reported it. */
    char launch_failure[512];
    /* The planning conversation bound at launch, and run notices typed into it. */
    char planning_head[TEXT], planning_instance[TEXT], notified[NATIVE_PLAN_NOTICES][112];
    size_t notified_count;
    unsigned launched_revision;
    /* The revision approved before its validation finished; it runs when
     * that validation is ready (plan_actions.c). 0: none. */
    unsigned approved_revision;
    bool follow_launched_run;
    bool projecting;
    char *source_bytes, *policy_bytes, *text;
    size_t source_length, policy_length, text_length, text_scroll, selected;
    unsigned long long assets_stamp;
    struct workflow_model graph;
};
bool native_plan_launch(struct app *app, const char *digest);
/* The launched revision ended without a run receipt, so it may be launched again. */
bool native_plan_launch_failed(const struct native_plan *p);
void native_plan_launch_tick(struct app *app, bool watch);
bool native_plan_converse(struct app *app, const struct head *h, const char *text, bool submit, bool focus);
void native_plan_notify_started(struct app *app);
void native_plan_notices_tick(struct app *app);
void native_plan_tick(struct app *app, bool watch);
bool native_plan_changed(struct native_plan *p);
bool native_plan_publishing(const struct native_plan *p);
void native_plan_message(struct native_plan *p, const char *text);
void native_plan_destroy(struct app *app);
bool native_plan_load(struct app *app, const char *path, const char *policy);
bool native_plan_compile(struct app *app);
void native_plan_returned(struct native_plan *p);
void native_plan_execute(struct app *app);
void native_plan_request_changes(struct app *app);
void native_plan_import(struct app *app);
void native_plan_proposal(struct app *app);
bool native_plan_proposal_load(struct app *app, const char *branch);
void native_plan_validate(struct app *app);
/* Planning actions (plan_actions.c): what screens and keys call. */
/* Asks what should change; false when it is cancelled or left empty. */
bool plan_feedback_form(struct app *app, const char *branch, const char *body, char *feedback, size_t size);
void plan_feedback_done(struct app *app);
void plan_action_approve(struct app *app);
void plan_actions_tick(struct app *app);
void plan_action_review(struct app *app, const char *run);
void plan_action_status(struct app *app, const char *run);
void plan_action_land(struct app *app, const char *worker);
/* A plan the head's agent published under planning (its draft's stat), not
 * sent back; Inbox lists it as "Plan ready". */
bool plan_action_published(const char *planning, struct stat *draft);
/* Inbox on a published plan: open it under the guided policy and approve
 * exactly that revision (Y), or send it back with feedback (F). */
void plan_action_approve_published(struct app *app, const char *branch);
void plan_action_return_published(struct app *app, const char *branch);
/* Inbox F on a failure: feedback typed into the planning agent's conversation. */
void plan_action_return_failure(struct app *app, const char *branch, const char *run, const char *what);
#endif
