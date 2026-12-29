#ifndef HYDRA_TUI_PULL_REQUESTS_H
#define HYDRA_TUI_PULL_REQUESTS_H
#include "capture.h"
/* The pull requests of this machine's heads, as `hydra pr --refresh` recorded
 * them (src/fleet/pull/pull.h describes the record): asked for in the
 * background, shown in Work, and listed in Inbox by what is new. Include after
 * internal.h. */
#include <time.h>

enum pull_group { PULL_CHECKS, PULL_REVIEW, PULL_OUTSIDE, PULL_GROUPS };
#define PULL_REQUESTS 64
struct pull_request {
    char branch[TEXT], number[24], state[16], review[32], url[512], commit[72], error[256];
    unsigned passed, failed, unfinished, total;
    bool draft;
    struct { char revision[40]; unsigned fresh, total; } groups[PULL_GROUPS];
    long long read_at;
    char *text; /* the whole record, for its items */
};
struct native_pulls {
    struct pull_request list[PULL_REQUESTS];
    size_t count;
    struct native_capture job;
    time_t asked;
};

/* Rereads the records; asks GitHub again when that is due (on a refresh). */
void pulls_refresh(struct app *app);
void pulls_tick(struct app *app, bool request);
/* Sets how often that is, from the text of the saved setting ("": the default). */
void pulls_every(struct app *app, const char *seconds);
void pulls_destroy(struct app *app);
const struct pull_request *pull_of_branch(const struct app *app, const char *branch);
/* An Inbox item is one group of one pull request: list index * groups + group. */
#define PULL_ENTRY(pull, group) ((pull) * PULL_GROUPS + (size_t)(group))
bool pull_listed(const struct app *app, size_t entry, bool *seen);
const struct pull_request *pull_of_entry(const struct app *app, size_t entry);
/* "2 checks failed", "1 running", "5 checks passed", and the review's state. */
void pull_state_text(const struct app *app, const struct pull_request *p, char *out, size_t size);
struct kt_style pull_tone(const struct pull_request *p);
void pull_lines(const struct app *app, size_t entry, char *title, size_t size, char *line, size_t line_size);
void pull_summary(struct app *app, size_t entry);
void pull_technical(struct app *app, size_t entry);
/* r (the exact text F sends), F and s in Inbox. */
void pull_review(struct app *app, size_t entry);
void pull_send(struct app *app, size_t entry);
void pull_toggle_seen(struct app *app, size_t entry);
#endif
