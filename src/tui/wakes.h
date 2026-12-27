#ifndef HYDRA_TUI_WAKES_H
#define HYDRA_TUI_WAKES_H
/* What wakes (hydra wake) want from the user, for Inbox: events by people
 * outside the project, events that could not start an agent, and wakes whose
 * check fails. Read with hydra wake tui-data. Include after internal.h. */
#include "keys.h"
#include <time.h>

#define WAKE_ITEMS 64
enum wake_kind { WAKE_ASKS, WAKE_NOT_STARTED, WAKE_BROKEN };
struct wake_item {
    enum wake_kind kind;
    /* id: of the event; empty for a broken wake. task: what the user told the
     * wake to do. problem: why it did not start or cannot check. */
    char wake[49], id[201], when[24], title[304], url[1004], task[1024], problem[1024], text[16500]; /* all that the agent gets */
    bool member;
};
struct native_wakes {
    struct wake_item *list;
    size_t count;
    struct native_capture job;
    time_t asked;
};
void wakes_tick(struct app *app, bool request);
void wakes_destroy(struct app *app);
/* Takes over an answer of hydra wake tui-data; false when it is not whole. */
bool wakes_accept(struct app *app, FILE *input);
void wake_lines(struct app *app, const struct wake_item *w, char *title, size_t size, char *line, size_t line_size);
/* The whole event in the viewer, which scrolls. */
void wake_read(struct app *app, const struct wake_item *w);
void wake_summary(struct app *app, const struct wake_item *w);
void wake_technical(struct app *app, const struct wake_item *w);
bool wake_applies(const struct wake_item *w, enum key_action action);
/* What a key does to the item, in words, or NULL for the general ones. */
const char *wake_words(const struct wake_item *w, enum key_action action);
void wake_perform(struct app *app, const struct wake_item *w, enum key_action action);
#endif
