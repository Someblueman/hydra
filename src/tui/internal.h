#ifndef HYDRA_TUI_INTERNAL_H
#define HYDRA_TUI_INTERNAL_H
/* What every part of the control centre uses: the system headers, the state it
 * shares (app.h), text and tones, drawing, and the selection. Included first, so
 * these reach the system headers. What belongs to one part has a header of its
 * own, included where it is used: work.h, outline.h, remote_view.h, run_text.h,
 * observations.h, capture.h, terminals.h, plan_view.h, statistics_view.h, diff.h,
 * settings_page.h, setup.h, onboarding_view.h, loop.h and actions.h. */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/select.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <langinfo.h>
#include "../kettle/kettle.h"
#include "../kettle/input.h"
#include "../kettle/keymap.h"
#include "../kettle/program.h"
#include "../hydra_tui_workflow.h"

#include "app.h"
#include "text.h"
struct transcript_layout;
extern char **environ;
#define HYDRA_TUI_VERSION "5.2.0"
#define HYDRA_TUI_PROTOCOL 2
enum tone { TONE_BASE, TONE_BORDER, TONE_TITLE, TONE_SELECTED, TONE_WARNING, TONE_DANGER, TONE_STRONG, TONE_SUCCESS, TONE_MUTED, TONE_FOCUS };
/* The views of diff.h and settings_page.h. */
#define VIEW_DIFF 10
#define VIEW_SETTINGS 11
/* Shared text layout (layout_text.c): labelled rows that wrap, names that
 * end in an ellipsis rather than a cut word, paths that keep head and tail,
 * and the lead block a detail screen opens with. */
#define DETAIL_LABEL 12
void fit_text(const struct app *app, const char *text, size_t width, char *out, size_t size);
void fit_path(const struct app *app, const char *path, size_t width, char *out, size_t size);
void labelled_at(struct app *app, int label_width, const char *label, const char *text, struct kt_style tone);
/* The latest runs a head launched: their plan and what comes next. */
void launched_runs(struct app *app, const struct head *head, size_t limit, const char *heading, int label);
/* Bytes of text that fit in width columns, preferring to break at a space. */
size_t wrap_length(const char *text, int width);
/* The bytes of the first character of text; 0 at its end. */
size_t character_length(const char *text, size_t length);
/* The bytes of text that fit width columns, always at least one character. */
size_t wrap_fit(const char *text, size_t length, size_t width);
/* The same, broken at a space when one is near the end. */
size_t wrap_chunk(const char *text, size_t length, size_t width);
void labelled(struct app *app, const char *label, const char *text, struct kt_style tone);
void labelled_skip(struct app *app, int label_width, const char *label, const char *text, struct kt_style tone, size_t *skip);
void paragraph_skip(struct app *app, const char *text, struct kt_style tone, size_t *skip);
void labelled_pair(struct app *app, const char *left_label, const char *left, struct kt_style left_tone,
                   const char *right_label, const char *right, struct kt_style right_tone);
void lead_block(struct app *app, const char *eyebrow, const char *title);
/* Shared text-view helpers (render.c) and the head details view (detail.c). */
void column(struct app *app, int x, int width, struct kt_style tone, const char *text);
void paragraph(struct app *app, const char *text, struct kt_style tone);
void section(struct app *app, const char *label);
/* Read-only captured output in the remaining content rows; see transcript.h. */
void transcript_view(struct app *app, const char *text, size_t length, struct transcript_layout *layout);
/* One logical line of a scrolled document: rows before scroll are counted,
 * visible rows drawn with tone; returns the line's wrapped rows. */
size_t transcript_line_view(struct app *app, const char *text, size_t length, struct kt_style tone, size_t row, size_t scroll);
void transcript_view_reset(struct app *app);
void pair(struct app *app, const char *left_label, const char *left, struct kt_style left_tone,
          const char *right_label, const char *right, struct kt_style right_tone);
void render_head_detail(struct app *app);
/* Details facts from what the control centre holds (detail_links.c): the
 * objective a head was started with ("" when none was recorded); the run
 * step that targets a head and the unfinished steps it waits on; and the
 * status the agent exited with, once Hydra's launcher recorded that it
 * left (-1 while nothing says so). */
const char *head_objective(struct app *app, const struct head *head);
bool head_step_link(const struct app *app, const struct head *head, char *out, size_t size);
int head_agent_exit(struct app *app, const struct head *head);
void go_back(struct app *app);
void enter_view(struct app *app, int view);
/* The screens in tab order: Work, Inbox, Hosts, Stats, Settings. */
#define TABS 5
extern const int tab_views[TABS];
void select_tab(struct app *app, int direction);
/* Opens a screen as a jump: Esc there comes back to the one it left. */
void screen_jump(struct app *app, int view);
/* Opens screen index (0 Work, 1 Inbox, 2 Hosts, 3 Stats, 4 Settings). */
void enter_screen(struct app *app, int index);
/* A frame that shows an age or elapsed time says so, to be redrawn as it advances. */
void clock_mark(void);
/* While drawing: something on this frame is working, so the frame is drawn
 * again for as long as one is. False when nothing is to move: a headless
 * frame, --no-motion, or no colours. */
bool motion_mark(const struct app *app);
bool parse_theme(const char *name, int *theme);
void style(struct app *app, enum tone tone);
void selection_mark(struct app *app, struct kt_rect row, bool focused);
/* The theme behind --theme and the t key (0 terminal, 1 dark, 2 light), and
 * the style a tone draws in. */
const struct kt_theme *tui_theme(int theme);
struct kt_style tone_style(int tone);
const char *theme_name(int theme);
void linef(struct app *app, const char *format, ...);
const char *display_status(const struct head *head);
/* A local agent stopped at a permission prompt or a question, and one whose
 * turn is over, in a terminal that is running. */
bool head_asks(const struct head *head);
bool head_turn_over(const struct head *head);
const char *status_label(const struct head *head);
struct kt_style status_tone(const struct head *head);
const char *dot(const struct app *app);
/* Footer freshness of data observed at observed_at. Returns the tone. */
struct kt_style snapshot_freshness(time_t observed_at, bool stale, bool headless, char *out, size_t size);
/* Formatting through a function, not snprintf at each call site: with
 * fortify on, macOS makes every snprintf a macro with a branch of its own,
 * and GCC warns, at some optimisation levels only, about a snprintf whose
 * arguments could be longer than its buffer. Text that does not fit is cut
 * on a character boundary. notice_set formats the status-line notice. */
#if defined(__GNUC__) || defined(__clang__)
#define TEXT_FORMAT __attribute__((format(printf, 3, 4)))
#define NOTICE_FORMAT __attribute__((format(printf, 2, 3)))
#else
#define TEXT_FORMAT
#define NOTICE_FORMAT
#endif
void text_set(char *buffer, size_t size, const char *format, ...) TEXT_FORMAT;
void text_append(char *buffer, size_t size, const char *format, ...) TEXT_FORMAT;
void notice_set(struct app *app, const char *format, ...) NOTICE_FORMAT;
bool frame_alloc(struct app *app);
void frame_free(struct app *app);
bool frame_begin(struct app *app);
/* Makes rect a mouse target for an item of the view's list. */
void record_hit(struct app *app, struct kt_rect rect, size_t item);
/* A row at app->line that names a key and what it does, the words after a
 * key column of `column` cells. Its hit is CHOICE_ROW(action): a click on it
 * performs the action. */
#define CHOICE_ROW(action) (((size_t)1 << 24) + (size_t)(action))
void choice_row(struct app *app, enum key_action action, const char *words, int column);
void frame_end(struct app *app, unsigned frame, bool headless);
/* The top bar: the brand, the screens as numbered tabs and the project summary. */
void chrome_header(struct app *app, struct kt_canvas *c);
void pane_rule_styled(struct kt_canvas *c, struct kt_rect r, const char *title, bool focused);
void chrome_footer(struct app *app, struct kt_canvas *c, const char *status, struct kt_style tone);
/* The status line alone (its chip and text), and what it says on a screen without its own. */
void chrome_status(struct app *app, struct kt_canvas *c, const char *status, struct kt_style tone);
void screen_status(struct app *app, char *out, size_t size, struct kt_style *tone, bool headless);
void canvas_text(struct kt_canvas *c, int x, int y, int width, struct kt_style tone, const char *format, ...);
void recovery_explain(const struct recovery *item, char *title, size_t title_size, char *detail, size_t detail_size);
/* Scrolls the help text by rows (negative: up). */
void help_scroll(struct app *app, int rows);
void render(struct app *app, unsigned frame, bool headless);
bool head_matches(const struct head *head, const char *search);
struct head *selected_head(struct app *app);
void retarget_selection(struct app *app);
size_t marked_index(const struct app *app, const char *branch);
void toggle_mark(struct app *app);
void select_all_visible(struct app *app);
const struct head *head_for_branch(const struct app *app, const char *branch);
/* A listed run by its id, or SIZE_MAX. */
size_t run_index(const struct app *app, const char *run);
/* The latest run, of one head (SIZE_MAX: of any) and only a running one when
 * active; SIZE_MAX when there is none. */
size_t latest_run_where(const struct app *app, size_t owner, bool active);
void record_snapshot(struct app *app, bool valid);
int accept_model_data(struct app *app, FILE *input);
void refresh_current_session(struct app *app);
bool head_stale(const struct app *app, const struct head *h);
size_t split_fields(char *line, char **fields, size_t capacity);
#endif
