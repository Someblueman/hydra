#ifndef HYDRA_TUI_REMOTE_VIEW_H
#define HYDRA_TUI_REMOTE_VIEW_H
#include "internal.h"

/* Work on other machines beside the local work (remote.c, location.c, remote_text.c). */

bool remote_listed(const struct app *app);
/* One workspace across local and remote execution (U11): remote.c composes
 * the model from the local and remote observations and keeps a disconnected
 * host's rows as its last observation; location.c filters by location;
 * remote_text.c words remote rows and hosts. */
struct remote_counts { size_t heads, tasks, hosts, hosts_down; };
bool head_remote(const struct head *h);
const struct host_observation *host_for_name(const struct app *app, const char *name);
void model_accept(struct app *app, struct model *next);
void model_release(struct app *app);
void remote_failed(struct app *app, const char *error);
long remote_age(const struct app *app);
const char *remote_action_refusal(const struct app *app, const struct head *h, char *out, size_t size);
void remote_counts(const struct app *app, struct remote_counts *n);
bool location_remote_only(const struct app *app);
bool head_visible(const struct app *app, const struct head *h);
bool task_matches(const struct task_observation *t, const char *search);
bool task_visible(const struct app *app, const struct task_observation *t);
const struct task_observation *selected_task(const struct app *app);
const char *location_label(const struct app *app, char *out, size_t size);
void location_set(struct app *app, const char *value);
void location_cycle(struct app *app);
const char *head_where(const struct head *h);
const char *remote_head_status(const struct app *app, const struct head *h);
const char *remote_agent_name(const struct head *h);
struct kt_style remote_head_tone(const struct app *app, const struct head *h);
void remote_observation_text(const struct app *app, const struct head *h, char *out, size_t size);
bool host_answering(const struct host_observation *host);
void host_state_text(const struct app *app, const struct host_observation *host, char *out, size_t size);
/* A receiver time in epoch seconds (confirmed, observed) as its age, "30s ago";
 * other text is shown as it is, "-" for none. */
void epoch_age_text(const char *value, char *out, size_t size);
/* A host that answers (or a finished setup not observed yet) with no work:
 * what to do, and the one command that starts a head there. */
extern const char *const HOST_START_TEXT;
void host_start_command(const char *name, char *out, size_t size);
bool host_awaits_work(const struct app *app, const char *name);
const char *task_status(const struct app *app, const struct task_observation *t);
struct kt_style task_tone(const struct app *app, const struct task_observation *t);
bool remote_footer_text(const struct app *app, char *out, size_t size, struct kt_style *tone);
void remote_retry(struct app *app, const char *host);
void remote_detail(struct app *app, const struct head *head);
void remote_technical(struct app *app, const struct head *head);
void task_detail(struct app *app, const struct task_observation *task);
#endif
