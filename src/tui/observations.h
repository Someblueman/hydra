#ifndef HYDRA_TUI_OBSERVATIONS_H
#define HYDRA_TUI_OBSERVATIONS_H
#include "internal.h"
#include "capture.h"

/* What is read in the background (observations.c, attention.c, activity.c), and the run and task decisions sent (controls*.c). */

#define NATIVE_EVIDENCE_LIMIT (1024U*1024U)
struct native_evidence {
    struct native_capture job;
    char run[80], step[65];
    char *text;
    size_t length;
    unsigned verdict;
    bool stale;
};
struct native_links {
    char project[128], root[SOURCE_TEXT];
    struct { char run[80], branch[TEXT]; } refs[512];
    size_t count;
    bool stale;
};
/* The sources read in the background (observations.c); attention keeps its
 * own request rules (attention.c). OBSERVE_REMOTE is the remote snapshot of
 * the registered hosts (U11). */
enum { OBSERVE_HEADS, OBSERVE_WORKFLOWS, OBSERVE_STATISTICS, OBSERVE_LINKS, OBSERVE_ATTENTION, OBSERVE_REMOTE, OBSERVE_SOURCES };
/* again: a read asked for while its source was being read; it starts when
 * that read ends, so the newest request is answered and reads never pile up.
 * preview reads the selected head's pane or step output (adapter.c) for the
 * head and kind it names. */
struct native_observations {
    struct native_capture jobs[OBSERVE_SOURCES];
    bool again[OBSERVE_SOURCES];
    /* The last complete CLI read of a workflow source: the stamp of the runs
     * it read (asked: of the read in flight), and for how many refreshes it
     * has been shown again without asking (observations.c). */
    struct { bool valid; unsigned long long stamp, asked; unsigned reused; } kept[OBSERVE_SOURCES];
    /* Heads: the head whose uncommitted files the latest refresh counted, and
     * the one now on screen with the moment it came there. */
    char counted[TEXT], shown[TEXT];
    struct timespec shown_at;
    struct native_capture preview;
    char preview_branch[TEXT];
    bool preview_headless, preview_again;
};
bool native_control_key(struct app *app, char key);
void native_observations_cancel(struct app *app, size_t source);
void native_observations_destroy(struct app *app);
void native_observations_tick(struct app *app, bool request);
/* Asks for a fresh read of one source without waiting for it; loading says
 * whether one is in flight. */
void native_observations_request(struct app *app, size_t source);
bool native_observations_loading(const struct app *app, size_t source);
/* Inferred head activity (activity.c), from the tmux answer the head snapshot
 * already asks for: one hydra child per change, none per refresh. */
void native_activity_tick(struct app *app);
void native_activity_destroy(struct app *app);
void native_attention_destroy(struct app *app);
void native_attention_tick(struct app *app, bool request);
void native_attention_read(struct app *app);
/* Whether a refresh reads attention: always while Inbox is shown, otherwise
 * every 15 s for its badge, and not when the store says nothing changed. */
bool native_observations_attention_due(struct app *app, time_t last);
bool native_attention_run_request(const struct app *app, const char *run, char *request, size_t size,
                                  char *step, size_t step_size);
bool native_links_accept(struct app *app, FILE *input);
bool native_attention_load(struct app *app, const char *path);
bool native_attention_review_load(struct app *app, const char *path);
void native_controls_tick(struct app *app);
bool native_control_submit(struct app *app, const char *run, const char *action, const char *request);
/* Remote task decisions outside Work (Inbox): the refusal reason for key
 * (Y, N, R or X) on a task, or NULL; and the task as observed now when it is
 * still exactly the one confirmed, else NULL. */
const char *native_fleet_task_refusal(const struct app *app, const struct task_observation *task, char key);
const struct task_observation *native_fleet_task_current(const struct app *app, const struct task_observation *target);
bool native_fleet_control_submit(struct app *app, const struct task_observation *task,
                                 const char *action, const char *request, const char *trust);
bool native_fleet_control_key(struct app *app, char key, const char *action);
void native_evidence_destroy(struct app *app);
void native_evidence_tick(struct app *app, bool watch);
void capture_preview(struct app *app);
void preview_tick(struct app *app);
bool preview_loading(const struct app *app);
bool preview_unread(struct app *app);
#endif
