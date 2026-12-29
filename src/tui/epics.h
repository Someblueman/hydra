#ifndef HYDRA_TUI_EPICS_H
#define HYDRA_TUI_EPICS_H
/* Epics (hydra epic): several plans that lead to one goal. The CLI works out
 * the state of each part (hydra epic --tui-data); this file keeps the last
 * answer, Work's Epic page draws its graph, and Inbox lists what waits for
 * the user. Include after internal.h. */
#include "capture.h"
#include "keys.h"
#include <time.h>

#define EPIC_PARTS 63
struct epic_row { char id[33], state[16], needs[2200], branch[TEXT], run[80], worker[TEXT], host[TEXT], next[1200]; };
struct epic_view {
    /* state: proposed, changed, running, paused, finished or landed. */
    char id[33], state[16], owner[TEXT], branch[TEXT], goal[2048];
    unsigned done;
    size_t count;
    struct epic_row part[EPIC_PARTS];
    /* The goal's own criteria: how many pass of how many, and whether that
     * was measured where the epic's branch is now ("current"), on an earlier
     * commit ("earlier") or not yet ("never"). No criteria: goal_total 0. */
    unsigned goal_pass, goal_total;
    char goal_measured[8];
};
struct native_epics {
    struct epic_view *list;
    size_t count;
    struct native_capture job;
    time_t asked;
    /* The epic shown last on purpose, and the part picked in it; without one
     * the page shows the part worth a look. */
    char picked[33], picked_in[33];
};
void epics_tick(struct app *app, bool request);
void epics_destroy(struct app *app);
/* Takes over an answer of hydra epic --tui-data; false when it is not whole. */
bool epics_accept(struct app *app, FILE *input);
/* The epic that proposed, holds, plans or builds on this branch, or NULL. */
const struct epic_view *epic_of_branch(const struct app *app, const char *branch);
/* The epic the page of the head that proposed several shows. */
void epic_show(struct app *app, const struct epic_view *e);
/* Whether the branch holds the result of a part, which lands with its epic. */
bool epic_holds(const struct app *app, const char *branch);
/* The epic of the selected head, or NULL. */
const struct epic_view *epic_selected(const struct app *app);
/* The selected head is the epic's own or the one that proposed it. */
bool epic_leads(const struct app *app);
/* The part the page shows. */
size_t epic_part_shown(const struct app *app, const struct epic_view *e);
void epic_page_draw(struct app *app, struct kt_rect r, bool focused);
bool epic_key_applies(const struct app *app, enum key_action action);
void epic_key(struct app *app, enum key_action action);
/* What an epic wants from the user, for Inbox. */
enum epic_ask { EPIC_ASKS_NOTHING, EPIC_ASKS_APPROVAL, EPIC_ASKS_HELP, EPIC_ASKS_LANDING };
enum epic_ask epic_asks(const struct epic_view *e);
/* The parts that failed or could not be merged: "store and search". */
void epic_troubled(const struct epic_view *e, char *out, size_t size);
void epic_approve(struct app *app, const struct epic_view *e);
void epic_land(struct app *app, const struct epic_view *e);
#endif
