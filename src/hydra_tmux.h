#ifndef HYDRA_TMUX_H
#define HYDRA_TMUX_H
#include "hydra_text.h"

/* Every tmux command of Hydra. Shared by hydra-tui and hydra-fleet, and the
 * only place that knows tmux's commands, formats and environment
 * (scripts/check-tmux-calls.sh). Nothing runs here: hydra-fleet waits for a
 * command (fleet/support/tmux.h), hydra-tui goes on drawing meanwhile.
 *
 * A call borrows its texts, which must live until it has run:
 *     struct tmux_call call = tmux_end_session(target);
 *     run(tmux_argv(&call));
 *
 * A target is "=<session>:" with or without "<window>.<pane>", or an ID that
 * tmux gave. "=" is exactly this name; a bare one is also taken as the start of
 * another's. */
#define TMUX_WORDS 40
struct tmux_call {
    const char *words[TMUX_WORDS];
    const char *socket;                 /* of another server than the usual one */
    bool utf8;                          /* also where the locale does not say so */
    char number[24], *argv[TMUX_WORDS + 5];
};
/* The words of the program, in call; valid as long as it stays where it is. */
char **tmux_argv(struct tmux_call *call);

/* --- the program and the server --- */

struct tmux_call tmux_version(void);
/* Whether what tmux_version or a person said names 3.0 or newer. */
bool tmux_recent(const char *version);
/* Whether this process runs in a terminal of tmux. */
bool tmux_inside(void);
/* The pane it runs in, or "". */
const char *tmux_own_pane(void);
/* The socket of that server, "" outside tmux. False when it cannot be told. */
HYDRA_MUST_USE bool tmux_own_socket(char *socket, size_t size);

/* What tmux_ask and the lists answer with. */
#define TMUX_SESSION_NAME "#{session_name}"
#define TMUX_SESSION_ID "#{session_id}"
#define TMUX_SOCKET "#{socket_path}"
#define TMUX_WINDOW_NUMBER "#{window_index}"
#define TMUX_PANE_ID "#{pane_id}"
#define TMUX_PANE_DIRECTORY "#{pane_current_path}"
#define TMUX_IN_HISTORY "#{pane_in_mode}"                                  /* "0" when it shows live output */
/* "<session>:<head ID>", and with the times of the windows' last output
 * "<session>:<time> <time> :<head ID>". A session name holds no colon. */
#define TMUX_SESSION_HEAD "#{session_name}:#{@hydra_head}"
#define TMUX_SESSION_ACTIVITY "#{session_name}:#{W:#{window_activity} }:#{@hydra_head}"
#define TMUX_PANE_PROGRAM "#{window_index}.#{pane_index} #{pane_current_command}"
#define TMUX_PANE_WINDOW "#{pane_id} #{window_id}"
/* About target, or without one (NULL) about where this process runs. */
struct tmux_call tmux_ask(const char *target, const char *format);
struct tmux_call tmux_announce(const char *text);
/* A global option; one that may be unknown asks quietly. */
struct tmux_call tmux_option(const char *name, bool quiet);

/* --- sessions --- */

struct tmux_call tmux_sessions(const char *format);
struct tmux_call tmux_has_session(const char *target);
/* settings are up to 8 "NAME=value" (tmux 3.2 or newer) or NULL, command the
 * first pane's program or NULL for a shell. */
struct tmux_call tmux_new_session(const char *name, const char *directory, char *const settings[], size_t count, const char *command);
struct tmux_call tmux_end_session(const char *target);
/* Which head a session is of, for TMUX_SESSION_HEAD. */
struct tmux_call tmux_mark_head(const char *target, const char *head);
struct tmux_call tmux_setting(const char *target, const char *name);        /* answers NAME=value */
struct tmux_call tmux_set(const char *target, const char *name, const char *value);
/* Shows it in the user's terminal, which may be one of tmux already. */
struct tmux_call tmux_show(const char *target);
struct tmux_call tmux_attach(const char *target);
/* Attaches only while the session is this head's, checked and done as one; id
 * is a session ID. The three parts are to free after the run, and NULL
 * without memory. */
struct tmux_guard { char *target, *condition, *attach; };
struct tmux_guard tmux_guard(const char *id, const char *project, const char *head, const char *instance);
struct tmux_call tmux_attach_if(const struct tmux_guard *guard);
struct tmux_call tmux_leave(void);

/* --- what a terminal shows --- */

/* lines before the visible ones, or TMUX_VISIBLE; joined undoes tmux's
 * wrapping. */
#define TMUX_VISIBLE (-1)
struct tmux_view { long long lines; bool colours, joined, utf8; };
struct tmux_call tmux_screen(const char *target, struct tmux_view view);
/* Gives a shell command a copy of all that the pane prints. */
struct tmux_call tmux_copy_output(const char *target, const char *command);
/* The same as a line for a shell in that pane; command is quoted already. */
void tmux_copy_output_line(struct hydra_text *line, const char *quoted);
/* A shell command as tmux_copy_output has to get it, to free, or NULL. */
char *tmux_literal(const char *command);
struct tmux_call tmux_enter_history(const char *target);
struct tmux_call tmux_leave_history(const char *target);

/* --- typing --- */

struct tmux_call tmux_type(const char *target, const char *text);
struct tmux_call tmux_press(const char *target, const char *key);           /* "Enter", "C-c" */
/* Text from standard input is kept under a name, pasted once and gone. */
struct tmux_call tmux_keep_text(const char *name);
struct tmux_call tmux_paste(const char *target, const char *name);
struct tmux_call tmux_drop_text(const char *name);

/* --- windows and panes --- */

struct tmux_call tmux_new_window(const char *target, const char *name, const char *directory);
struct tmux_call tmux_only_window(const char *window);                      /* closes the others */
struct tmux_call tmux_move_window(const char *window, const char *target);
struct tmux_call tmux_select_window(const char *window);
struct tmux_call tmux_rename_window(const char *window, const char *name);
/* Windows and panes of the session count from 0, whatever the user's do. */
struct tmux_call tmux_windows_from_zero(const char *target);
struct tmux_call tmux_panes_from_zero(const char *target);
/* The arrangement a window was opened with, kept with it. */
struct tmux_call tmux_mark_layout(const char *window, const char *layout);
struct tmux_call tmux_arrange(const char *window, const char *layout);
enum tmux_among { TMUX_OF_WINDOW, TMUX_OF_SESSION, TMUX_OF_SERVER };
/* The panes, one a line; format NULL is tmux's usual line. */
struct tmux_call tmux_panes(enum tmux_among among, const char *target, const char *format);
/* A new pane "-h" beside or "-v" below. tmux_split_part gives it 30% and
 * answers its ID: tmux 3.4 fails -p in a session that nobody has attached to,
 * tmux 3.0 does not know a percentage for -l. */
struct tmux_call tmux_split(const char *target, const char *direction, const char *directory);
struct tmux_call tmux_split_part(const char *pane, const char *direction, const char *directory, bool old);
struct tmux_call tmux_only_pane(const char *pane);                          /* closes the others */
struct tmux_call tmux_select_pane(const char *pane);
struct tmux_call tmux_title_pane(const char *pane, const char *title);
struct tmux_call tmux_pane_rows(const char *pane, const char *rows);
struct tmux_call tmux_join_pane(const char *pane, const char *target);
/* The same without showing it, and as a window of its own. */
struct tmux_call tmux_return_pane(const char *pane, const char *target);
struct tmux_call tmux_break_pane(const char *pane, const char *target);

/* --- keys --- */

/* A key without prefix that runs a shell command (from tmux_key_command) while
 * the condition holds, and is typed otherwise. */
#define TMUX_PRESSED(key) "send-keys " key
#define TMUX_IN_SESSION(name) "[ \"" TMUX_SESSION_NAME "\" = \"" name "\" ]"
struct tmux_call tmux_bind(const char *key, const char *condition, const char *command, const char *otherwise);
struct tmux_call tmux_unbind(const char *key);
char *tmux_key_command(const char *command);                                /* to free, or NULL */
#endif
