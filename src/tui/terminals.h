#ifndef HYDRA_TUI_TERMINALS_H
#define HYDRA_TUI_TERMINALS_H
#include "internal.h"
#include "capture.h"
#include "../kettle/pty_posix.h"
#include "../kettle/terminal.h"

/* The terminals of agents that are attached here (terminals.c, terminal_*.c). */

#define NATIVE_TERMINALS 4
#define NATIVE_TERMINAL_CELLS (512U * 256U)
struct native_terminal {
    struct kt_pty client;
    struct kt_terminal_model *screen;
    struct kt_cell *cells, *history;
    char head[TEXT], instance[TEXT], label[TEXT];
    char remote_host[128], remote_project[SOURCE_TEXT];
    size_t scroll;
    bool scrolling;
    /* A remote client was sent into its host's tmux copy mode by Ctrl-B [. */
    bool remote_history;
    /* tmux sized the window to another, smaller client: the drawn view shows
     * tmux's dotted fill beyond that window (set while drawing). */
    bool foreign_size;
    /* Hydra-authored input waiting for the attached client to come up; a
     * submitted entry sends Enter as a separate, later keystroke. */
    char *outbox[4];
    bool outbox_submit[4], received, enter_pending;
    size_t outbox_count;
    /* Which outbox entry holds notes on a diff (1: the next; 0: none), and
     * the branch they are on (diff_notes_typed). */
    size_t notes_entry;
    char notes_branch[TEXT];
    struct timespec outbox_at;
    /* Input beyond what the client's queue holds (a large paste), sent on as
     * the client reads; later keys queue behind it so order is kept. */
    char *backlog;
    size_t backlog_length, backlog_sent;
    size_t before_history; /* unsent bytes when the history command began */
    /* The tmux command that enters or leaves the pane's history, and the one
     * asked for while it ran. Keys typed meanwhile are held in the backlog,
     * so they reach the pane only once it has changed mode. */
    struct native_capture history_job;
    int history_op, history_next;
    bool held;
};
struct native_terminals {
    struct native_terminal slots[NATIVE_TERMINALS];
    size_t selected;
};
/* Internal views borrow app; destroy functions release their owned view state. */
bool native_terminal_focused(struct app *app);
/* The agent-pane layer (terminal_input.c): whether a key or mouse event is
 * its to handle, the handling, and a paste (true when the layer took it). */
bool native_terminal_wants(struct app *app, const struct kt_event *e);
void native_terminal_event(struct app *app, const struct kt_event *e);
bool native_terminal_paste(struct app *app, const char *bytes, size_t length);
struct native_terminal *native_terminal_selected(struct app *app);
/* The listed head a terminal belongs to, or NULL. */
const struct head *terminal_head(const struct app *app, const struct native_terminal *t);
void native_terminal_attention(struct app *app, const struct native_terminal *t, char *out, size_t size);
struct native_terminal *native_terminal_for_head(struct app *app, const struct head *h);
/* The client attached to the head, connected or not; NULL when none is. */
struct native_terminal *native_terminal_any_for_head(struct app *app, const struct head *h);
bool native_terminal_attach_head(struct app *app, const struct head *h);
bool native_terminal_deliver(struct app *app, struct native_terminal *t, const char *text, bool submit);
const char *native_agent_name(const struct head *h);
bool head_terminal_gone(const struct head *h);
void native_terminal_close(struct app *app, struct native_terminal *t);
/* Enters (or leaves) the agent's own tmux history for a local attachment
 * without waiting for tmux; where that history is unavailable the client's
 * model scrolls. */
void native_terminal_history(struct app *app, struct native_terminal *t, bool enter);
void native_terminals_destroy(struct app *app);
bool native_terminal_attach(struct app *app);
void native_terminal_send(struct app *app, struct native_terminal *t, const void *bytes, size_t length);
void native_terminals_pump(struct app *app);
void native_terminal_draw(struct app *app, struct native_terminal *t, struct kt_canvas *c, bool focused);
#endif
