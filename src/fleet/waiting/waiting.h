#ifndef HYDRA_FLEET_WAITING_H
#define HYDRA_FLEET_WAITING_H
#include "fleet/state/heads.h"
#include "hydra_text.h"
#include <stdint.h>

/* What an interactive agent waits for, and how it is answered without its
 * terminal.
 *
 * A head's terminal looks the same whether its agent works or has stopped at a
 * question, so the agent has to say so itself; a screen that only looks like a
 * question is never taken for one. head/listen.c starts each agent so that it
 * does, and HYDRA_NO_AGENT_HOOKS=1 turns all of it off:
 *   claude               hooks, which call hydra adapter claude-hook
 *   codex, copilot, agy  OSC 7501 program status reports in the output, of
 *                        which tmux hands a copy to hydra adapter agent-output
 *   gemini               its window title, one of three fixed texts, likewise
 *   custom profiles      OSC 7501, when their agent sends it
 *   opencode             a plugin, which writes to hydra adapter agent-status
 *
 * The record is instances/<instance>/waiting: one line per open wait,
 * since<TAB>kind<TAB>key<TAB>detail, absent when nothing waits. Kinds:
 *   permission  a tool needs approval
 *   question    the agent asked something
 *   turn        the agent finished its turn and has nothing else running
 * Keys are <agent>/<tool>/<digest of the input> for Claude Code, where `-` is
 * the main agent and a subagent has its own ID, `notice` and `turn`; for the
 * others status/<id>. state/lifecycle.c and src/tui/store_heads.c read it.
 *
 * Claude Code shows its own prompt while the hook of a permission still runs,
 * and takes whichever answers first. So the hook that records a wait stays, and
 * hydra reply hands it the answer: that answer belongs to one request and can
 * reach no other prompt. Only a finished turn is answered by typing, into a
 * prompt that is seen to be empty.
 *
 * instances/<instance>/requests/<since>-<digest>/ holds one open request:
 *   text       what the agent asks, for people to read
 *   input      the tool's input, as JSON
 *   questions  one line for each question: 1 when several options may be
 *              chosen, the question and its options, still escaped as in JSON
 *   listener   the process ID of the hook that waits; written last
 *   answer     what hydra reply hands over; the hook renames it to the
 *              directory's name with .taken before it passes it on, and with
 *              .passed after
 * requests/turn/text is what the agent said at the end of its turn, and
 * requests/turn/typed is there until the agent confirms a text typed into it. */

/* --- call.c: what one hook of Claude Code was given --- */

/* Bytes of a tool's input that can be shown and answered here. */
#define CALL_LIMIT 131072U
struct call {
    char event[81], agent[81], tool[81], type[81]; /* safe characters only */
    long tasks;            /* background tasks that still run */
    char detail[164];      /* the question, or the tool and what it would do */
    char digest[17];       /* tells two calls of a tool apart */
    char *mode, *transcript; /* the permission mode, the file of the session */
    /* For hydra reply: the input as it came, what to show, and the questions
     * file. big: too long for that, and these are not whole. */
    char *input, *text, *questions;
    bool big;
};
/* Reads one JSON object from fd to its end. An input of any length is read
 * through, and only the beginning of what it holds is kept. */
HYDRA_MUST_USE bool call_read(struct call *call, int fd);
void call_free(struct call *call);

/* --- plain.c --- */

/* One printable line of at most 160 bytes, without half a character; "-" when
 * nothing is left. */
void waiting_detail(char out[164], const char *text);
/* Makes control characters but line breaks and tabs, and the marks that hide
 * text or change its direction, a "?" each: people approve what they read. */
void waiting_plain(char *text);
/* Undoes a JSON string's escapes of line breaks, tabs, quotes and strokes; the
 * others stay visible. */
void waiting_unescape(char *text);

/* --- record.c --- */

/* The instance an agent reports for. */
struct instance { struct f_head head; char id[64], directory[F_PATH]; };
/* Whether it is the head's current one, with its agent not gone. */
bool instance_current(const struct instance *instance);
HYDRA_MUST_USE bool instance_of(struct instance *instance, const char *project, const char *head, const char *id);
/* The lock of its record; waited for two seconds. */
HYDRA_MUST_USE bool instance_lock(const struct instance *instance, const char *operation);
void instance_unlock(const struct instance *instance);

/* Which waits are over: that with the key, those whose key starts with prefix,
 * finished turns, notices, or all. */
struct over { const char *key, *prefix; bool turn, notice, all; };
struct waiting { const char *kind, *key, *detail; int64_t since; };
/* Takes out the waits that are over and adds one, unless wait is NULL, whose
 * since it sets. The caller holds the lock. */
HYDRA_MUST_USE bool record_change(const struct instance *instance, const struct over *over, struct waiting *wait);
/* Whether the record still holds this wait. */
bool record_open(const struct instance *instance, const char *since, const char *key);
/* Ends one wait, under the lock. */
void record_drop(const struct instance *instance, const char *since, const char *key);
/* Tells what happened, as an event of the head. */
void instance_event(const struct instance *instance, const char *type, const char *agent, const char *payload);

/* --- request.c: a request that can be answered from elsewhere --- */

/* requests/<since>-<last part of the key>, or requests/turn */
HYDRA_MUST_USE bool request_directory(const struct instance *instance, const char *since, const char *key, char out[F_PATH]);
/* Keeps what the agent said at the end of its turn. */
void request_turn(const struct instance *instance, const struct call *call);
/* Offers a wait for an answer. False when it is left to the terminal: a request
 * too long to show, and one in a mode that never shows a prompt. */
HYDRA_MUST_USE bool request_offer(const char *directory, const struct call *call);
/* Waits for the answer and prints it. Ends without one when the wait left the
 * record (it was answered in the terminal, and the tool has finished) or the
 * agent is gone. */
void request_await(const struct instance *instance, const char *directory, const char *since, const char *key);
/* Hands an answer to the hook that waits, until it was passed on. */
enum handed { HANDED, HANDED_ENDED, HANDED_TWICE, HANDED_LATE, HANDED_BUSY, HANDED_UNWRITTEN, HANDED_LEFT, HANDED_UNCONFIRMED };
enum handed request_hand_over(const struct instance *instance, const char *directory, const char *since, const char *key, const char *decision);

/* --- prompt.c --- */

/* Whether Claude Code's prompt is on screen and empty. A draft, a menu or
 * another program is none. */
bool prompt_empty(const char *screen);

/* --- usage.c --- */

/* Adds up the tokens an instance's agent has used so far, from the session files
 * that Claude Code and Codex keep for resuming, and keeps only the sums, never
 * anything of the conversation:
 *   projects/<project>/usage/<instance>.<session>  D rows, one per hour
 *   limits/<agent>                                 L rows, one per window
 * Counting from the start each time makes a repeated or missed report harmless.
 * Codex writes the account's limits in the same files; Claude Code tells them
 * only to its status line (head/listen.c). transcript may be NULL. */
void usage_record(const struct instance *instance, const char *profile, const char *transcript);

/* --- commands --- */

/* hydra adapter claude-hook <project> <head> <instance> [request]: JSON on
 * standard input. Run by the settings file of the instance, never by hand. */
int hook_command(int argc, char **argv);
/* hydra adapter agent-output <profile> <project> <head> <instance>: a pane's
 * output on standard input. agent-status takes lines of
 * state<TAB>kind<TAB>id<TAB>detail, with "-" for nothing. States:
 *   blocked  waits for the user; kind is permission or question
 *   working  goes on, so its wait and the last turn are over
 *   done     finished its turn
 *   idle     stopped by the user, or it dropped a question the user dismissed
 *   clear    the wait <id> is over */
int agent_output_command(int argc, char **argv);
int agent_status_command(int argc, char **argv);
/* hydra reply */
int reply_command(int argc, char **argv);

/* status.c takes what output.c heard. */
struct status_row { const char *state, *kind, *id, *detail; };
typedef bool (*status_take)(void *context, const struct status_row *row);
/* Reads a pane's output and gives each change it reports, at once: a report is
 * often the last thing written before a prompt. Ends when take says so. */
void output_read(int fd, bool titles, status_take take, void *context);
#endif
