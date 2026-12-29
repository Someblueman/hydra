#include "internal.h"
#include "diff.h"
#include "hosts.h"
#include "loop.h"
#include "observations.h"
#include "onboarding_view.h"
#include "plan_view.h"
#include "remote_view.h"
#include "run_text.h"
#include "settings_page.h"
#include "setup.h"
#include "statistics_view.h"
#include "terminal.h"
#include "terminals.h"
#include "transcript.h"
#include "work.h"
#include "snapshot.h"
#include "attention.h"
#include "inbox.h"
/* Command-line parsing and process entry point. */

static int parse_size(const char *value, int *cols, int *rows) {
    char *end;
    long width, height;
    errno = 0; width = strtol(value, &end, 10);
    if (errno || end == value || *end != 'x' || width < 20 || width > 4096) return -1;
    value = end + 1; height = strtol(value, &end, 10);
    if (errno || end == value || *end || height < 6 || height > 4096) return -1;
    *cols = (int)width; *rows = (int)height;
    return 0;
}

static void usage(FILE *out) {
    fputs("usage: hydra-tui [--theme terminal|dark|light] [--no-color] [--no-motion] [--ascii] [--fleet]\n"
          "  [--view work|inbox|hosts|stats|settings, or detail|overview: Work on its Details or Run page]\n"
          "  [--location all|local|remote|HOST]\n"
          "  [--version|--protocol-version|--print-keys|--diagnostics|--hydra PATH|--task BRANCH]\n"
          "  [--data]\n"
          "  [--headless-fixture FILE [--remote-fixture FILE] [--workflow-fixture FILE]\n"
          "   [--statistics-fixture FILE] [--attention-fixture FILE]... [--review-fixture FILE] [--limits-fixture DIRECTORY]\n"
          "   [--diff-fixture FILE] [--settings-fixture FILE]\n"
          "   [--onboarding-fixture FILE [--onboarding-intent FILE]\n"
          "   [--onboarding-screen list|detail|changes|intent|select|review] [--onboarding-dump]]\n"
          "   [--keys KEYS]... --size COLSxROWS --frames N]\n", out);
}

/* The screens by name, and Work on one of its pages: detail (Details)
 * and overview (Run). *page is the Work page, or -1. A name that is not one
 * of them is refused; the names of earlier releases that only stood for one
 * of these are refused with the name to use. */
static int parse_view(const char *name, int *page) {
    static const struct { const char *name; int view, page; } names[] = {
        {"work", 7, -1}, {"detail", 7, WORK_DETAILS}, {"overview", 7, WORK_RUN},
        {"inbox", 9, -1}, {"hosts", 6, -1}, {"stats", 8, -1}, {"settings", VIEW_SETTINGS, -1}};
    static const char *const renamed[][2] = {
        {"heads", "work"}, {"workspace", "work"}, {"coordination", "detail"}, {"workflows", "overview"},
        {"attention", "inbox"}, {"recovery", "inbox"}, {"statistics", "stats"}};
    size_t i;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (!strcmp(name, names[i].name)) { *page = names[i].page; return names[i].view; }
    for (i = 0; i < sizeof(renamed) / sizeof(renamed[0]); i++)
        if (!strcmp(name, renamed[i][0])) {
            fprintf(stderr, "hydra-tui: --view %s was removed; use --view %s\n", name, renamed[i][1]);
            return -1;
        }
    fprintf(stderr, "hydra-tui: unknown view '%s'; --view takes work, inbox, hosts, stats, settings, detail or overview\n", name);
    return -1;
}

/* The page --view or --diagnostics asked for shows until the selection moves. */
static void start_page(struct app *app, int page) {
    if (page < 0 || app->view != 7 || !native_workspace_init(app)) return;
    if (page == WORK_RUN && !work_page_available(app, WORK_RUN) && overview_run(app) != SIZE_MAX) { app->run_row = true; app->workflow_run = overview_run(app); }
    app->workspace->chosen = page;
    app->workspace->chosen_for[0] = '\0';
}

/* A fixture is one observation; a local and a remote one compose like the
 * live adapters do. */
static int accept_fixture(struct app *app, const char *fixture) {
    char error[TEXT] = "";
    struct model *next = malloc(sizeof(*next));
    if (!next) { fputs("native model allocation failed\n", stderr); return 2; }
    if (load_fixture(fixture, next, error, sizeof(error)) != 0) { free(next); fprintf(stderr, "%s\n", error); return 2; }
    model_accept(app, next);
    return 0;
}

/* Onboarding fixtures (H5): recorded fleet envelopes shown in the Hosts tab. */
struct onboarding_fixtures { const char *export_file, *intent_file, *screen; bool dump; };


/* Headless attention, review and key fixtures: attention streams load in
 * order (an unreadable later one is a failed refresh), the review document
 * binds to the selected attention item, and keys replay before the first
 * frame so a fixture screen is the one those keys reach interactively. */
struct screen_fixtures {
    const char *attention[2], *review, *diff, *settings, *limits, *keys[2];
    size_t attention_count, key_count;
};

static void app_release(struct app *app) {
    free(app->workflows);
    native_workspace_destroy(app);
    native_terminals_destroy(app);
    native_observations_destroy(app);
    native_activity_destroy(app);
    native_attention_destroy(app);
    inbox_destroy(app);
    native_plan_destroy(app);
    native_setup_destroy(app);
    native_onboarding_destroy(app);
    hosts_destroy(app);
    statistics_destroy(app);
    transcript_free(app->transcript);
    frame_free(app);
    model_release(app);
}

static bool prepare_screen(struct app *app, const struct screen_fixtures *f) {
    size_t i;
    /* An unreadable stream is a screen too: unavailable, or stale after a good one. */
    for (i = 0; i < f->attention_count; i++) (void)native_attention_load(app, f->attention[i]);
    inbox_refresh(app);
    if (f->limits) limits_read(&app->limits, f->limits);
    if (f->settings && !settings_load(app, f->settings)) { fprintf(stderr, "settings fixture cannot be read: %s\n", f->settings); return false; }
    if (app->view == 7) (void)native_workspace_init(app);
    if (f->diff && (!selected_head(app) || !diff_page_load(app, selected_head(app)->branch, f->diff))) {
        fprintf(stderr, "diff fixture needs a head and a readable file: %s\n", f->diff); return false;
    }
    /* The first key string selects the item the review binds to; the second
     * navigates inside the review. */
    for (i = 0; f->key_count && f->keys[0][i]; i++) headless_key(app, f->keys[0][i]);
    if (f->review && !native_attention_review_load(app, f->review) && !app->review) {
        fprintf(stderr, "review fixture needs a selected attention item: %s\n", f->review); return false;
    }
    for (i = 0; f->key_count > 1U && f->keys[1][i]; i++) headless_key(app, f->keys[1][i]);
    return true;
}


/* What the command line asks for besides what it sets in the app itself. */
struct startup {
    const char *fixture, *remote_fixture, *workflow_fixture, *statistics_fixture, *theme;
    struct onboarding_fixtures onboarding;
    struct screen_fixtures screen;
    unsigned frames;
    int page;
    bool explicit_view, print_keys, print_data;
};

static int render_fixture(struct app *app, const struct startup *start) {
    const struct onboarding_fixtures *onboarding = &start->onboarding;
    unsigned frame;
    int status = accept_fixture(app, start->fixture);
    if (!status && start->remote_fixture) status = accept_fixture(app, start->remote_fixture);
    if (!status && (onboarding->export_file || onboarding->intent_file)) {
        app->view = 6;
        status = native_onboarding_fixture(app, onboarding->export_file, onboarding->intent_file, onboarding->screen);
        if (!status && onboarding->dump) { native_onboarding_dump(app, stdout); native_onboarding_destroy(app); model_release(app); return ferror(stdout) ? 3 : 0; }
    }
    if (status) return status;
    record_snapshot(app, true);
    if (start->workflow_fixture && load_workflow_fixture(app, start->workflow_fixture)) return 2;
    /* --task selects a head, as it does when the interactive view opens; a
     * remote task is selected by its task id. */
    if (app->pending_task[0] && head_for_branch(app, app->pending_task))
        app->selected = (size_t)(head_for_branch(app, app->pending_task) - app->model.heads);
    else if (app->pending_task[0]) {
        size_t i;
        for (i = 0; i < app->model.task_count; i++)
            if (!strcmp(app->model.tasks[i].task_id, app->pending_task)) { app->task_row = true; app->task_selected = i; }
    }
    if (start->statistics_fixture && load_statistics_fixture(app, start->statistics_fixture)) return 2;
    start_page(app, start->page);
    if (!prepare_screen(app, &start->screen)) return 2;
    for (frame = 1U; frame <= start->frames && !terminal_stopped(); frame++) render(app, frame, true);
    app_release(app);
    if (terminal_stopped()) return terminal_exit_status();
    return ferror(stdout) ? 3 : 0;
}

/* Whether the locale's characters are UTF-8. The release build's C library
 * (musl) calls a missing locale UTF-8, so one has to be named as well. */
static bool utf8_locale(void) {
    const char *name = getenv("LC_ALL");
    if (name == NULL || !name[0]) name = getenv("LC_CTYPE");
    if (name == NULL || !name[0]) name = getenv("LANG");
    return name != NULL && name[0] && !strcasecmp(nl_langinfo(CODESET), "UTF-8");
}

/* app is main's static object and starts zeroed. */
static void initialize_app(struct app *app) {
    terminal_pipe_signal();
    setlocale(LC_CTYPE, "");
    app->hydra = getenv("HYDRA_BIN_CMD") == NULL ? "hydra" : getenv("HYDRA_BIN_CMD");
    app->cols = 80; app->rows = 24;
    app->no_color = getenv("NO_COLOR") != NULL;
    app->still = getenv("HYDRA_TUI_MOTION") != NULL && !strcmp(getenv("HYDRA_TUI_MOTION"), "off");
    app->ascii = !utf8_locale();
    /* Dark by default: the terminal's own sixteen colours cannot show the
     * surfaces the screens are drawn with. --theme, HYDRA_TUI_THEME
     * and Settings choose another, the palette's "Theme" cycles them. */
    app->theme = 1;
    app->view = 7;
}

static bool location_option(struct app *app, const char *value) {
    if (!value[0] || strlen(value) >= sizeof(app->location)) return false;
    copy_text(app->location, sizeof(app->location), strcmp(value, "all") ? value : "");
    return true;
}

static bool task_option(struct app *app, const char *branch) {
    if (!branch[0] || strlen(branch) >= sizeof(app->pending_task)) return false;
    copy_text(app->pending_task, sizeof(app->pending_task), branch);
    return true;
}

static bool frame_option(const char *value, unsigned *frames) {
    return parse_unsigned(value, frames) && *frames > 0U && *frames <= 100U;
}

static void diagnostic_option(struct app *app, struct startup *start) {
    app->diagnostics = true;
    if (!start->explicit_view) { app->view = 7; start->page = WORK_DETAILS; }
}

/* Prints the keys in effect as a keys file. A file that was not applied as
 * written is reported on stderr and fails the command, so it also validates. */
static int print_keys_option(struct app *app) {
    const struct native_keys *keys = native_keys(app);
    native_keys_print(app, stdout);
    if (keys->problem[0]) fprintf(stderr, "hydra-tui: %s\n", keys->problem);
    if (fflush(stdout) != 0 || ferror(stdout)) return 3;
    return keys->problem[0] ? 1 : 0;
}

/* How an option was received: refused means that the reason is on stderr. */
enum option_end { OPTION_TAKEN, OPTION_WRONG, OPTION_REFUSED };

/* Options without a value. --data prints the head snapshot read from the
 * state store and exits. */
static enum option_end flag_option(struct app *app, struct startup *start, const char *option) {
    const struct { const char *name; bool *flag; } flags[] = {
        {"--no-color", &app->no_color}, {"--no-motion", &app->still}, {"--ascii", &app->ascii},
        {"--print-keys", &start->print_keys}, {"--data", &start->print_data}, {"--onboarding-dump", &start->onboarding.dump}};
    size_t i;
    for (i = 0; i < sizeof(flags) / sizeof(flags[0]); i++)
        if (!strcmp(option, flags[i].name)) { *flags[i].flag = true; return OPTION_TAKEN; }
    if (!strcmp(option, "--diagnostics")) { diagnostic_option(app, start); return OPTION_TAKEN; }
    if (!strcmp(option, "--fleet")) { app->fleet = true; copy_text(app->location, sizeof(app->location), "remote"); return OPTION_TAKEN; }
    if (strcmp(option, "--store")) return OPTION_WRONG;
    fputs("hydra-tui: --store was removed: the state store is always read; start it without the option\n", stderr);
    return OPTION_REFUSED;
}

/* Where the text of an option goes that is kept as it is; NULL for others. */
static const char **text_option(struct app *app, struct startup *start, const char *option) {
    const struct { const char *name, **text; } texts[] = {
        {"--hydra", &app->hydra}, {"--theme", &start->theme}, {"--headless-fixture", &start->fixture},
        {"--remote-fixture", &start->remote_fixture}, {"--workflow-fixture", &start->workflow_fixture},
        {"--statistics-fixture", &start->statistics_fixture}, {"--onboarding-fixture", &start->onboarding.export_file},
        {"--onboarding-intent", &start->onboarding.intent_file}, {"--onboarding-screen", &start->onboarding.screen},
        {"--review-fixture", &start->screen.review}, {"--limits-fixture", &start->screen.limits},
        {"--settings-fixture", &start->screen.settings}, {"--diff-fixture", &start->screen.diff}};
    size_t i;
    for (i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) if (!strcmp(option, texts[i].name)) return texts[i].text;
    return NULL;
}

/* An option that may be given twice. */
static bool one_more(const char *kept[2], size_t *count, const char *value) {
    if (*count == 2U) return false;
    kept[(*count)++] = value;
    return true;
}

static enum option_end value_option(struct app *app, struct startup *start, const char *option, const char *value) {
    const char **text = text_option(app, start, option);
    bool right;
    if (text) { *text = value; return OPTION_TAKEN; }
    if (!strcmp(option, "--task")) return task_option(app, value) ? OPTION_TAKEN : OPTION_REFUSED;
    if (!strcmp(option, "--frames")) return frame_option(value, &start->frames) ? OPTION_TAKEN : OPTION_REFUSED;
    if (!strcmp(option, "--view")) {
        start->explicit_view = true;
        app->view = parse_view(value, &start->page);
        return app->view < 0 ? OPTION_REFUSED : OPTION_TAKEN;
    }
    if (!strcmp(option, "--location")) right = location_option(app, value);
    else if (!strcmp(option, "--attention-fixture")) right = one_more(start->screen.attention, &start->screen.attention_count, value);
    else if (!strcmp(option, "--keys")) right = one_more(start->screen.keys, &start->screen.key_count, value);
    else right = parse_size(value, &app->cols, &app->rows) == 0; /* --size */
    return right ? OPTION_TAKEN : OPTION_WRONG;
}

static bool takes_value(struct app *app, struct startup *start, const char *option) {
    static const char *const names[] = {"--task", "--frames", "--view", "--location", "--attention-fixture", "--keys", "--size"};
    size_t i;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) if (!strcmp(option, names[i])) return true;
    return text_option(app, start, option) != NULL;
}

/* Reads the command line. False when the program ends with *status. */
static bool read_options(struct app *app, struct startup *start, int argc, char **argv, int *status) {
    enum option_end end;
    int i;
    for (i = 1; i < argc; i++) {
        bool version = !strcmp(argv[i], "--version");
        if (version) printf("Hydra TUI %s protocol %d\n", HYDRA_TUI_VERSION, HYDRA_TUI_PROTOCOL);
        else if (!strcmp(argv[i], "--protocol-version")) { printf("%d\n", HYDRA_TUI_PROTOCOL); version = true; }
        if (version) { *status = 0; return false; }
        if (i + 1 < argc && takes_value(app, start, argv[i])) { end = value_option(app, start, argv[i], argv[i + 1]); i++; }
        else end = flag_option(app, start, argv[i]);
        if (end == OPTION_TAKEN) continue;
        if (end == OPTION_WRONG) usage(stderr);
        *status = 2;
        return false;
    }
    return true;
}

/* Whether a fixture was named that only a headless rendering reads. */
static bool stray_fixture(const struct startup *start) {
    const struct screen_fixtures *screen = &start->screen;
    return start->remote_fixture || start->workflow_fixture || start->statistics_fixture || start->onboarding.export_file ||
        start->onboarding.intent_file || screen->attention_count || screen->review || screen->diff || screen->settings ||
        screen->limits || screen->key_count;
}

static bool theme_option(struct app *app, const char *theme) {
    if (!theme || parse_theme(theme, &app->theme)) return true;
    fputs("hydra-tui: theme must be terminal, dark, or light\n", stderr);
    return false;
}

int main(int argc, char **argv) {
    /* Static, not automatic: the model is several megabytes, more than a
     * lowered stack limit (ulimit -s) leaves room for. */
    static struct app app;
    static struct startup start;
    int status;
    start.frames = 1U; start.page = -1; start.theme = getenv("HYDRA_TUI_THEME");
    initialize_app(&app);
    if (!read_options(&app, &start, argc, argv, &status)) return status;
    if (start.print_data) return snapshot_print(app.hydra, stdout);
    if (!theme_option(&app, start.theme)) return 2;
    /* Deterministic rendering reads a keys file only when one is named. */
    native_keys_load(&app, start.fixture == NULL);
    if (start.print_keys) return print_keys_option(&app);
    if (start.fixture != NULL) return render_fixture(&app, &start);
    if (stray_fixture(&start)) { usage(stderr); return 2; }
    /* Work is the view unless --view named another (initialize_app). */
    settings_restore(&app, start.theme != NULL);
    start_page(&app, start.page);
    status = interactive_main(&app);
    app_release(&app);
    return status;
}
