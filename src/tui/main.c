#include "internal.h"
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

/* Where the file of an option that names one document goes; NULL for others. */
static const char **document_option(struct screen_fixtures *f, const char *option) {
    if (!strcmp(option, "--review-fixture")) return &f->review;
    if (!strcmp(option, "--limits-fixture")) return &f->limits;
    if (!strcmp(option, "--settings-fixture")) return &f->settings;
    return strcmp(option, "--diff-fixture") ? NULL : &f->diff;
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


static int render_fixture(struct app *app, const char *fixture, const char *remote_fixture, const char *workflow_fixture,
                      const char *statistics_fixture, const struct onboarding_fixtures *onboarding,
                      const struct screen_fixtures *screen, unsigned frames, int page) {
    unsigned frame;
    int status = accept_fixture(app, fixture);
    if (!status && remote_fixture) status = accept_fixture(app, remote_fixture);
    if (!status && (onboarding->export_file || onboarding->intent_file)) {
        app->view = 6;
        status = native_onboarding_fixture(app, onboarding->export_file, onboarding->intent_file, onboarding->screen);
        if (!status && onboarding->dump) { native_onboarding_dump(app, stdout); native_onboarding_destroy(app); model_release(app); return ferror(stdout) ? 3 : 0; }
    }
    if (status) return status;
    record_snapshot(app, true);
    if (workflow_fixture && load_workflow_fixture(app, workflow_fixture)) return 2;
    /* --task selects a head, as it does when the interactive view opens; a
     * remote task is selected by its task id. */
    if (app->pending_task[0] && head_for_branch(app, app->pending_task))
        app->selected = (size_t)(head_for_branch(app, app->pending_task) - app->model.heads);
    else if (app->pending_task[0]) {
        size_t i;
        for (i = 0; i < app->model.task_count; i++)
            if (!strcmp(app->model.tasks[i].task_id, app->pending_task)) { app->task_row = true; app->task_selected = i; }
    }
    if (statistics_fixture && load_statistics_fixture(app, statistics_fixture)) return 2;
    start_page(app, page);
    if (!prepare_screen(app, screen)) return 2;
    for (frame = 1U; frame <= frames && !terminal_stopped(); frame++) render(app, frame, true);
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

static void diagnostic_option(struct app *app, bool explicit_view, int *page) {
    app->diagnostics = true;
    if (!explicit_view) { app->view = 7; *page = WORK_DETAILS; }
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

/* Options that only set a flag; false for anything else. --data prints the
 * head snapshot read from the state store and exits. */
static bool flag_option(struct app *app, const char *option, bool *print_keys, bool *print_data) {
    if (strcmp(option, "--no-color") == 0) app->no_color = true;
    else if (strcmp(option, "--no-motion") == 0) app->still = true;
    else if (strcmp(option, "--ascii") == 0) app->ascii = true;
    else if (strcmp(option, "--print-keys") == 0) *print_keys = true;
    else if (strcmp(option, "--data") == 0) *print_data = true;
    else return false;
    return true;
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
    const char *fixture = NULL, *remote_fixture = NULL;
    const char *workflow_fixture = NULL;
    const char *statistics_fixture = NULL;
    struct onboarding_fixtures onboarding = {NULL, NULL, NULL, false};
    struct screen_fixtures screen = {{NULL, NULL}, NULL, NULL, NULL, NULL, {NULL, NULL}, 0, 0};
    unsigned frames = 1U;
    int index;
    bool explicit_view = false, print_keys = false, print_data = false;
    int page = -1;
    const char *theme = getenv("HYDRA_TUI_THEME");
    initialize_app(&app);
    for (index = 1; index < argc; index++) {
        if (strcmp(argv[index], "--version") == 0) {
            printf("Hydra TUI %s protocol %d\n", HYDRA_TUI_VERSION, HYDRA_TUI_PROTOCOL); return 0;
        } else if (strcmp(argv[index], "--protocol-version") == 0) {
            printf("%d\n", HYDRA_TUI_PROTOCOL); return 0;
        } else if (strcmp(argv[index], "--hydra") == 0 && index + 1 < argc) app.hydra = argv[++index];
        else if (strcmp(argv[index], "--task") == 0 && index + 1 < argc) {
            if (!task_option(&app, argv[++index])) return 2;
        }
        else if (strcmp(argv[index], "--fleet") == 0) { app.fleet = true; copy_text(app.location, sizeof(app.location), "remote"); }
        else if (strcmp(argv[index], "--location") == 0 && index + 1 < argc) {
            if (!location_option(&app, argv[++index])) { usage(stderr); return 2; }
        }
        else if (strcmp(argv[index], "--headless-fixture") == 0 && index + 1 < argc) fixture = argv[++index];
        else if (strcmp(argv[index], "--remote-fixture") == 0 && index + 1 < argc) remote_fixture = argv[++index];
        else if (strcmp(argv[index], "--workflow-fixture") == 0 && index + 1 < argc) workflow_fixture = argv[++index];
        else if (strcmp(argv[index], "--statistics-fixture") == 0 && index + 1 < argc) statistics_fixture = argv[++index];
        else if (strcmp(argv[index], "--onboarding-fixture") == 0 && index + 1 < argc) onboarding.export_file = argv[++index];
        else if (strcmp(argv[index], "--onboarding-intent") == 0 && index + 1 < argc) onboarding.intent_file = argv[++index];
        else if (strcmp(argv[index], "--onboarding-screen") == 0 && index + 1 < argc) onboarding.screen = argv[++index];
        else if (strcmp(argv[index], "--onboarding-dump") == 0) onboarding.dump = true;
        else if (strcmp(argv[index], "--attention-fixture") == 0 && index + 1 < argc) {
            if (screen.attention_count == 2U) { usage(stderr); return 2; }
            screen.attention[screen.attention_count++] = argv[++index];
        }
        else if (document_option(&screen, argv[index]) && index + 1 < argc) *document_option(&screen, argv[index]) = argv[index + 1], index++;
        else if (strcmp(argv[index], "--keys") == 0 && index + 1 < argc) {
            if (screen.key_count == 2U) { usage(stderr); return 2; }
            screen.keys[screen.key_count++] = argv[++index];
        }
        else if (strcmp(argv[index], "--size") == 0 && index + 1 < argc) {
            if (parse_size(argv[++index], &app.cols, &app.rows) != 0) { usage(stderr); return 2; }
        } else if (strcmp(argv[index], "--frames") == 0 && index + 1 < argc) {
            if (!frame_option(argv[++index], &frames)) return 2;
        } else if (strcmp(argv[index], "--view") == 0 && index + 1 < argc) {
            const char *view = argv[++index];
            explicit_view = true;
            app.view = parse_view(view, &page);
            if (app.view < 0) return 2;
        } else if (strcmp(argv[index], "--diagnostics") == 0) diagnostic_option(&app, explicit_view, &page);
        else if (strcmp(argv[index], "--theme") == 0 && index + 1 < argc) theme = argv[++index];
        else if (strcmp(argv[index], "--store") == 0) {
            fputs("hydra-tui: --store was removed: the state store is always read; start it without the option\n", stderr);
            return 2;
        }
        else if (!flag_option(&app, argv[index], &print_keys, &print_data)) { usage(stderr); return 2; }
    }
    if (print_data) return snapshot_print(app.hydra, stdout);
    if (!theme_option(&app, theme)) return 2;
    /* Deterministic rendering reads a keys file only when one is named. */
    native_keys_load(&app, fixture == NULL);
    if (print_keys) return print_keys_option(&app);
    if (fixture != NULL) {
        return render_fixture(&app, fixture, remote_fixture, workflow_fixture, statistics_fixture, &onboarding, &screen, frames, page);
    }
    if (remote_fixture || workflow_fixture || statistics_fixture || onboarding.export_file || onboarding.intent_file ||
        screen.attention_count || screen.review || screen.diff || screen.settings || screen.limits || screen.key_count) { usage(stderr); return 2; }
    /* Work is the view unless --view named another (initialize_app). */
    settings_restore(&app, theme != NULL);
    start_page(&app, page);
    index = interactive_main(&app);
    app_release(&app);
    return index;
}
