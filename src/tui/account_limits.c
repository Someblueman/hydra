#include "internal.h"
#include "store.h"

#define LIMITS_EVERY 5
/* From here on a window is worth a warning. */
#define NEARLY_FULL 80

static void limits_file(struct native_limits *limits, const char *directory, const char *agent) {
    char path[STORE_PATH], line[128];
    FILE *in;
    if ((size_t)snprintf(path, sizeof(path), "%s/%s", directory, agent) >= sizeof(path)) return;
    in = fopen(path, "r");
    if (!in) return;
    while (limits->count < LIMIT_ROWS && fgets(line, sizeof(line), in)) {
        long long observed, resets;
        unsigned minutes, percent;
        if (sscanf(line, "L\t%lld\t%u\t%u\t%lld", &observed, &minutes, &percent, &resets) != 4 || !minutes || percent > 100) continue;
        limits->rows[limits->count++] = (struct account_limit){agent, minutes, percent, (time_t)observed, (time_t)resets};
    }
    fclose(in);
}

void limits_read(struct native_limits *limits, const char *directory) {
    limits->count = 0;
    limits_file(limits, directory, "claude");
    limits_file(limits, directory, "codex");
}

void limits_tick(struct app *app) {
    const char *home = getenv("HYDRA_HOME"), *user = getenv("HOME");
    char directory[STORE_PATH];
    time_t now = time(NULL);
    if (app->limits.read_at && now >= app->limits.read_at && now - app->limits.read_at < LIMITS_EVERY) return;
    app->limits.read_at = now;
    if (home && home[0]) snprintf(directory, sizeof(directory), "%s/limits", home);
    else snprintf(directory, sizeof(directory), "%s/.hydra/limits", user ? user : "");
    limits_read(&app->limits, directory);
}

static bool over(const struct account_limit *l, time_t now) { return l->resets <= now; }

const struct account_limit *limits_fullest(const struct native_limits *limits, time_t now) {
    const struct account_limit *most = NULL;
    size_t i;
    for (i = 0; i < limits->count; i++)
        if (!over(&limits->rows[i], now) && (!most || limits->rows[i].percent > most->percent)) most = &limits->rows[i];
    return most;
}

void limit_window_text(const struct account_limit *l, char *out, size_t size) {
    if (l->minutes == 10080) copy_text(out, size, "week");
    else if (l->minutes % 1440 == 0) snprintf(out, size, "%u day%s", l->minutes / 1440, l->minutes == 1440 ? "" : "s");
    else if (l->minutes % 60 == 0) snprintf(out, size, "%u hour%s", l->minutes / 60, l->minutes == 60 ? "" : "s");
    else snprintf(out, size, "%u min", l->minutes);
}

/* "resets 16:40" today, "resets Mon" within a week, else the date. */
static void reset_text(const struct account_limit *l, time_t now, char *out, size_t size) {
    struct tm at;
    const char *form = l->resets - now < 86400 ? "resets %H:%M" : l->resets - now < 7 * 86400 ? "resets %a" : "resets %d %b";
    if (over(l, now)) { copy_text(out, size, "has reset"); return; }
    if (!localtime_r(&l->resets, &at) || !strftime(out, size, form, &at)) out[0] = '\0';
}

static struct kt_style limit_tone(unsigned percent) {
    if (percent >= 95) return KT_DANGER;
    return percent >= NEARLY_FULL ? KT_WARNING : KT_STYLE(KT_COLOR_ACCENT, KT_COLOR_SURFACE, 0);
}

static void limit_row(const struct app *app, struct kt_canvas *c, struct kt_rect r, const struct account_limit *l, time_t now) {
    struct kt_progress bar;
    char window[24], share[8], reset[24];
    bool reset_passed = over(l, now);
    int bar_width = r.width - 16 - 5 - 14;
    limit_window_text(l, window, sizeof(window));
    reset_text(l, now, reset, sizeof(reset));
    snprintf(share, sizeof(share), reset_passed ? "--" : "%u%%", l->percent);
    canvas_text(c, r.x, r.y, 7, KT_BASE, "%s", l->agent);
    canvas_text(c, r.x + 7, r.y, 8, KT_MUTED, "%s", window);
    if (bar_width >= 6) {
        kt_progress_init(&bar);
        bar.percent = false;
        bar.fill = limit_tone(l->percent);
        bar.fill.bg = KT_KEEP; /* the last, partly filled cell stands on the track */
        bar.track = KT_STYLE(KT_COLOR_BORDER, app->rich ? KT_COLOR_RAISED : KT_COLOR_SURFACE, 0);
        kt_progress_set(&bar, reset_passed ? 0 : (double)l->percent / 100);
        kt_progress_view(&bar, c, (struct kt_rect){r.x + 16, r.y, bar_width, 1});
    } else bar_width = 0;
    (void)kt_text_aligned(c, (struct kt_rect){r.x + 16 + bar_width, r.y, 5, 1}, share, KT_ALIGN_RIGHT,
                          l->percent >= NEARLY_FULL && !reset_passed ? limit_tone(l->percent) : KT_BASE);
    canvas_text(c, r.x + 16 + bar_width + 6, r.y, r.width - 22 - bar_width, KT_FAINT, "%s", reset);
}

void limits_draw(const struct app *app, struct kt_canvas *c, struct kt_rect r) {
    time_t now = time(NULL);
    size_t i;
    /* A free row between the bars, where all of them still fit. */
    int each = (int)app->limits.count * 2 <= r.height ? 2 : 1;
    kt_text(c, (struct kt_rect){r.x, r.y, r.width, 1}, "Account limits", KT_STYLE(KT_COLOR_MUTED, KT_COLOR_SURFACE, KT_BOLD));
    for (i = 0; i < app->limits.count && (int)i * each + 1 < r.height; i++)
        limit_row(app, c, (struct kt_rect){r.x, r.y + 1 + (int)i * each, r.width, 1}, &app->limits.rows[i], now);
}
