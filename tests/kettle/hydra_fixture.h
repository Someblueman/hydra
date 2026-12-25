#ifndef HYDRA_PTY_FIXTURE_H
#define HYDRA_PTY_FIXTURE_H
#include "pty_support.h"
struct hf_fixture {
    char root[4096], build[4096], base[4096], repo[4096], home[4096];
    char hydra[4096], tui[4096], tmux[4096], socket[4096], output[262144];
};
/* One fixture per driver. Cleanup aborts only registered PTYs and its tmux socket.
 * A guardian process kills the private tmux server and removes the fixture on
 * every exit path, including failures and signals; HYDRA_TEST_KEEP_FIXTURE=1
 * keeps the directory (never the server). */
void hf_init(struct hf_fixture *f, const char *name, const char *repo_name, bool copied_plan,
             bool tmux);
/* A committed git repository and nothing else: Hydra has not seen it. */
void hf_git_init(struct hf_fixture *f);
/* hf_git_init, then `hydra init --no-agent --trust`. */
void hf_commit_init(struct hf_fixture *f);
/* Every head's shell prompts with "$ " from now on. */
void hf_short_prompt(struct hf_fixture *f);
const char *hf_run(struct hf_fixture *f, const char *input, int expected, const char *const argv[]);
void hf_open(struct hf_fixture *f, struct kt_session *s);
/* Successful end: checks that no server remains, then removes the fixture. */
void hf_finish(struct hf_fixture *f);
void hf_trim(char *text);
void hf_glob_one(const char *pattern, char *out, size_t capacity);
size_t hf_glob_count(const char *pattern);
size_t hf_count(const char *text, const char *needle);
void hf_file(struct hf_fixture *f, const char *relative, char *out, size_t capacity);
/* Whether a run's recorded state is the expected one. */
bool hf_state_is(const char *run_dir, const char *expected);
/* Whether a row of Work's list (its first 32 columns) shows text. */
bool hf_listed(struct kt_session *s, const char *text);
void hf_until_listed(struct kt_session *s, const char *text, double seconds);
/* The row of a dialog's title and the columns of its side borders; false when
 * the dialog is not on screen whole. */
bool hf_dialog_bounds(struct kt_session *s, const char *title, int *top, int *left, int *right);
/* The screen at 40x10, 80x24 and 140x40, each saved in dir and without overflow. */
void hf_sizes_saved(struct kt_session *s, const char *dir, const char *name, const char *what);
/* Imports a plan from Work; the Plan page opens with focus. */
void hf_import(struct kt_session *s, const char *draft, const char *policy);
/* Shorthand over a driver's own fixture f and session s. */
#define RUN(...) hf_run(&f, NULL, 0, (const char *[]){__VA_ARGS__, NULL})
#define REFUSE(...) hf_run(&f, NULL, -2, (const char *[]){__VA_ARGS__, NULL})
#define H(...) RUN(f.hydra, __VA_ARGS__)
#define S(keys) kt_send(&s, (keys))
#define U(marker, seconds) kt_until(&s, (marker), (seconds))
#endif
