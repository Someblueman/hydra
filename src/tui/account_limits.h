#ifndef HYDRA_TUI_ACCOUNT_LIMITS_H
#define HYDRA_TUI_ACCOUNT_LIMITS_H
/* The limits of the accounts agents run under, as the agents reported them
 * (src/fleet/waiting/usage.c keeps them under $HYDRA_HOME/limits). Read again every
 * few seconds; a window whose reset has passed says so instead of a number
 * nobody confirmed. Included by internal.h. */
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#define LIMIT_ROWS 8
struct account_limit {
    const char *agent;
    unsigned minutes, percent;
    time_t observed, resets;
};
struct native_limits {
    struct account_limit rows[LIMIT_ROWS];
    size_t count;
    time_t read_at;
};

struct app;
struct kt_canvas;
struct kt_rect;
void limits_tick(struct app *app);
/* Reads <directory>/claude and <directory>/codex. */
void limits_read(struct native_limits *limits, const char *directory);
/* The fullest window that has not been reset, or NULL. */
const struct account_limit *limits_fullest(const struct native_limits *limits, time_t now);
/* "5 hours", "week". */
void limit_window_text(const struct account_limit *l, char *out, size_t size);
/* A row per window: the agent and window, a bar, the share and its reset. */
void limits_draw(const struct app *app, struct kt_canvas *c, struct kt_rect area);
#endif
