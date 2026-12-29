#include "settings.h"
#include "pull_requests.h"
#include "actions.h"
#include "capture.h"
#include "settings_page.h"
/* The Settings screen: reading what is set, its keys, and changing a setting
 * through the command a user would type for it. See settings.h. */

#define READ_BUDGET_MS 15000L
#define WRITE_BUDGET_MS 20000L

static struct native_settings *settings_state(struct app *app) {
    if (app->settings) return app->settings;
    app->settings = calloc(1U, sizeof(*app->settings));
    if (app->settings) app->settings->job.fd = -1;
    return app->settings;
}

void settings_destroy(struct app *app) {
    if (!app->settings) return;
    native_capture_destroy(&app->settings->job);
    free(app->settings);
    app->settings = NULL;
}

/* ---- reading ------------------------------------------------------------------ */

/* The selection stays on its setting though the list may have changed. */
static bool take_document(struct native_settings *s, const char *text) {
    struct settings_model *next = malloc(sizeof(*next));
    enum setting_id rows[SETTINGS], selected = settings_selected(s);
    size_t count, i;
    s->failed = !next || !settings_parse(next, text);
    if (s->failed) { free(next); return false; }
    s->model = *next;
    free(next);
    s->read = true;
    count = settings_rows(&s->model, rows);
    for (i = 0; i < count; i++) if (rows[i] == selected) break;
    s->selected = i < count ? i : 0;
    return true;
}

static bool take_stream(struct native_settings *s, FILE *input) {
    char *text = calloc(1U, SETTINGS_BYTES);
    bool ok = input && text && fread(text, 1U, SETTINGS_BYTES - 1U, input) > 0 && take_document(s, text);
    if (input) (void)fclose(input);
    free(text);
    if (!ok) s->failed = true;
    return ok;
}

void settings_read(struct app *app) {
    char *argv[] = {(char *)app->hydra, (char *)"tui", (char *)"--settings-data", NULL};
    struct native_settings *s = settings_state(app);
    if (!s || !app->program || s->job.pid) return;
    if (!native_capture_start(&s->job, argv, READ_BUDGET_MS)) s->failed = true;
}

/* Also the first read when Hydra opened on this screen. */
void settings_tick(struct app *app) {
    struct native_settings *s = app->settings;
    if (app->view == VIEW_SETTINGS && (!s || (!s->read && !s->failed && !s->job.pid))) { settings_read(app); return; }
    if (s && s->job.pid && native_capture_step(&s->job)) (void)take_stream(s, native_capture_take(&s->job));
}

bool settings_load(struct app *app, const char *path) {
    struct native_settings *s = settings_state(app);
    return s && take_stream(s, fopen(path, "r"));
}

/* ---- changing ----------------------------------------------------------------- */

/* Runs one command for a setting; its output is shown when it fails. */
static bool command_run(struct app *app, char *const argv[], const char *failure) {
    char output[8192];
    if (!run_captured(app, argv, output, sizeof(output), WRITE_BUDGET_MS)) return true;
    action_failed(app, failure, output);
    show_result(app, failure, output);
    return false;
}

/* What the control centre does with its own settings right away. */
static void screen_apply(struct app *app, enum setting_id id) {
    const char *value = app->settings->model.value[id];
    if (id == SETTING_THEME && !parse_theme(value[0] ? value : "dark", &app->theme)) app->theme = 1;
    if (id == SETTING_MOTION) app->still = !strcmp(value, "off");
    if (id == SETTING_PULLS) pulls_every(app, value);
}

static bool settings_again(struct app *app) {
    char *argv[] = {(char *)app->hydra, (char *)"tui", (char *)"--settings-data", NULL}, *text = malloc(SETTINGS_BYTES);
    bool ok;
    native_capture_destroy(&app->settings->job);
    app->settings->job.fd = -1;
    ok = text && !run_captured(app, argv, text, SETTINGS_BYTES, READ_BUDGET_MS) && take_document(app->settings, text);
    free(text);
    return ok;
}

/* A project's settings need a project Hydra knows, as a new task does. */
static bool project_known(struct app *app, enum setting_id id) {
    char *argv[] = {(char *)app->hydra, (char *)"init", NULL};
    if (settings_table[id].group < GROUP_PROJECT || app->settings->model.registered) return true;
    return command_run(app, argv, "Could not register this project");
}

static bool value_set(struct app *app, enum setting_id id, const char *value, bool remove) {
    struct settings_command command;
    settings_command(&command, app->hydra, &app->settings->model, id, value, remove);
    return command_run(app, command.argv, "The setting was not changed");
}

/* Reads everything again and says what the setting is now. */
static void changed(struct app *app, enum setting_id id) {
    char value[2048], text[TEXT];
    if (!settings_again(app)) { toast(app, KT_TOAST_WARNING, "Changed, but the settings could not be read again"); return; }
    screen_apply(app, id);
    settings_value(&app->settings->model, id, value, sizeof(value));
    text_set(text, sizeof(text), "%s: %.300s", settings_table[id].name, value);
    toast(app, KT_TOAST_SUCCESS, text);
}

static void change_to(struct app *app, enum setting_id id, const char *value) {
    if (project_known(app, id) && value_set(app, id, value, false)) changed(app, id);
}

/* ---- the forms ---------------------------------------------------------------- */

/* The options of a choice, copied: a refresh may replace the model while the
 * dialog is open. The first gives the setting back to its fallback. */
struct options { char value[SETTINGS_AGENTS + 2][256], words[SETTINGS_AGENTS + 2][300]; const char *shown[SETTINGS_AGENTS + 2]; size_t count, now; };

static void option_add(struct options *o, const char *value, const char *words) {
    if (o->count >= SETTINGS_AGENTS + 2) return;
    copy_text(o->value[o->count], sizeof(o->value[0]), value);
    copy_text(o->words[o->count], sizeof(o->words[0]), words);
    o->shown[o->count] = o->words[o->count];
    o->count++;
}

static void option_now(struct options *o, const char *value, const char *note) {
    char words[300];
    for (o->now = 0; o->now < o->count; o->now++) if (!strcmp(o->value[o->now], value)) return;
    text_set(words, sizeof(words), "%s%s", value, note);
    option_add(o, value, words);
    o->now = o->count - 1U;
}

static const char *nobody_words(enum setting_id id) {
    if (id == SETTING_HEADS) return "decide each time";
    if (id == SETTING_STEPS) return "the plan's author";
    return id == SETTING_REVIEW ? "nobody" : "as everywhere";
}

static void agent_options(const struct settings_model *m, enum setting_id id, struct options *o) {
    const struct settings_agents *agents = &m->agents[id == SETTING_HEADS || id == SETTING_PROJECT_HEADS ? AGENTS_HEADS : AGENTS_STEPS];
    size_t i;
    option_add(o, "", nobody_words(id));
    for (i = 0; i < agents->count; i++) option_add(o, agents->name[i], !strcmp(agents->name[i], "none") ? "a plain terminal" : agents->name[i]);
    option_now(o, m->value[id], " (not found)");
}

static void fixed_options(const struct settings_model *m, enum setting_id id, struct options *o) {
    const char *value, *words;
    size_t i;
    for (i = 0; (value = settings_choice(id, i, &words)) != NULL; i++) option_add(o, value, words);
    option_now(o, m->value[id][0] ? m->value[id] : o->value[0], id == SETTING_PULLS ? " seconds" : "");
}

static void choose(struct app *app, enum setting_id id) {
    struct options *o = calloc(1U, sizeof(*o));
    struct kt_field field;
    if (!o) return;
    memset(&field, 0, sizeof(field));
    if (settings_table[id].kind == SET_AGENT) agent_options(&app->settings->model, id, o);
    else fixed_options(&app->settings->model, id, o);
    field.kind = KT_FIELD_CHOICE; field.options = o->shown; field.option_count = o->count; field.choice = o->now;
    if (settings_table[id].kind == SET_AGENT) field.hint = "Agents Hydra found on this computer; left and right choose";
    if (dialog_form_body(app, settings_table[id].name, settings_table[id].help, &field, 1) == 0 && field.choice != o->now)
        change_to(app, id, o->value[field.choice]);
    free(o);
}

/* A whole number in the setting's bounds, or nothing for its fallback. */
static bool number_valid(void *context, const char *text, char *error, size_t size) {
    const struct setting *setting = context;
    char *end;
    long value;
    if (!text[0]) return true;
    errno = 0;
    value = strtol(text, &end, 10);
    if (!errno && !*end && text[0] >= '0' && text[0] <= '9' && (text[0] != '0' || !text[1]) && value >= setting->least && value <= setting->most) return true;
    text_set(error, size, "A whole number from %ld to %ld", setting->least, setting->most);
    return false;
}

/* The limits count the disk in KiB; people in GB, rounded up. */
static void typed_now(const struct settings_model *m, enum setting_id id, char *out, size_t size) {
    long long gb = 1024LL * 1024LL;
    if (id == SETTING_DISK) text_set(out, size, "%lld", (atoll(m->value[id]) + gb - 1) / gb);
    else copy_text(out, size, m->value[id]);
}

static void write_value(struct app *app, enum setting_id id) {
    const struct setting *setting = &settings_table[id];
    char value[256], before[256], hint[120];
    struct kt_textinput input;
    struct kt_field field;
    typed_now(&app->settings->model, id, before, sizeof(before));
    copy_text(value, sizeof(value), before);
    kt_textinput_init(&input, value, sizeof(value));
    memset(&field, 0, sizeof(field));
    if (setting->kind == SET_NUMBER) {
        input.validate = number_valid; input.validate_context = (void *)setting;
        text_set(hint, sizeof(hint), "%ld to %ld; empty is %s, what Hydra does by itself", setting->least, setting->most, setting->fallback);
    } else copy_text(hint, sizeof(hint), "Empty: none");
    field.kind = KT_FIELD_TEXT; field.input = &input; field.hint = hint;
    if (dialog_form_body(app, setting->name, setting->help, &field, 1) != 0 || !strcmp(value, before)) return;
    change_to(app, id, value[0] ? value : setting->fallback);
}

/* One form adds an entry, removes one, or both. */
static void edit_list(struct app *app, enum setting_id id) {
    struct settings_list *list = malloc(sizeof(*list));
    const char *shown[SETTINGS_ITEMS + 1];
    char entry[204] = "";
    struct kt_textinput input;
    struct kt_field fields[2];
    bool added = false, removed = false;
    size_t i;
    if (!list) return;
    *list = *settings_items(&app->settings->model, id);
    shown[0] = "nothing";
    for (i = 0; i < list->count; i++) shown[i + 1U] = list->item[i];
    kt_textinput_init(&input, entry, sizeof(entry));
    memset(fields, 0, sizeof(fields));
    fields[0].kind = KT_FIELD_TEXT; fields[0].label = "Add"; fields[0].input = &input;
    fields[0].hint = id == SETTING_TOOLS ? "Such as npm" : "Such as migrations/ or *.sql";
    fields[1].kind = KT_FIELD_CHOICE; fields[1].label = "Remove"; fields[1].options = shown; fields[1].option_count = list->count + 1U;
    if (dialog_form_body(app, settings_table[id].name, settings_table[id].help, fields, list->count ? 2U : 1U) == 0 &&
        (entry[0] || fields[1].choice) && project_known(app, id)) {
        added = entry[0] && value_set(app, id, entry, false);
        if (fields[1].choice && (added || !entry[0])) removed = value_set(app, id, list->item[fields[1].choice - 1U], true);
        if (added || removed) changed(app, id);
    }
    free(list);
}

static void flip(struct app *app, enum setting_id id) {
    const struct settings_model *m = &app->settings->model;
    if (id == SETTING_MOTION) change_to(app, id, strcmp(m->value[id], "off") ? "off" : "");
    else change_to(app, id, m->value[id][0] ? "" : "on");
}

static void change(struct app *app) {
    enum setting_id id;
    if (!app->settings || !app->settings->read || !app->program) return;
    id = settings_selected(app->settings);
    switch (settings_table[id].kind) {
    case SET_SWITCH: flip(app, id); break;
    case SET_AGENT: case SET_CHOICE: choose(app, id); break;
    case SET_LIST: edit_list(app, id); break;
    default: write_value(app, id); break;
    }
}

/* ---- keys --------------------------------------------------------------------- */

static void move(struct native_settings *s, long step) {
    enum setting_id rows[SETTINGS];
    long count = (long)settings_rows(&s->model, rows), at = (long)s->selected + step;
    s->selected = (size_t)(at < 0 ? 0 : at >= count ? count - 1 : at);
}

bool settings_applies(const struct app *app) { return app->settings && app->settings->read; }

void settings_subject(const struct app *app, char *out, size_t size) {
    if (settings_applies(app)) copy_text(out, size, settings_table[settings_selected(app->settings)].name);
}

const char *settings_change_label(const struct app *app) {
    return settings_applies(app) && settings_table[settings_selected(app->settings)].kind == SET_SWITCH ? "turn on/off" : "change";
}

bool settings_perform(struct app *app, enum key_action action) {
    long page;
    if (action < KEY_SETTINGS_UP || action > KEY_SETTINGS_CHANGE) return false;
    if (!settings_applies(app)) return true;
    page = app->settings->page_rows > 4 ? app->settings->page_rows - 3 : 1;
    app->notice[0] = '\0';
    switch (action) {
    case KEY_SETTINGS_UP: move(app->settings, -1); break;
    case KEY_SETTINGS_DOWN: move(app->settings, 1); break;
    case KEY_SETTINGS_PAGE_UP: move(app->settings, -page); break;
    case KEY_SETTINGS_PAGE_DOWN: move(app->settings, page); break;
    default: change(app); break;
    }
    return true;
}

/* A click selects a setting; one on the selected setting changes it. */
void settings_click(struct app *app, size_t item, unsigned button) {
    enum setting_id rows[SETTINGS];
    size_t count, i;
    if (!settings_applies(app)) return;
    if (button == 64U || button == 65U) { move(app->settings, button == 64U ? -1 : 1); return; }
    if (button) return;
    if (item == CHOICE_ROW(KEY_SETTINGS_CHANGE) || item == (size_t)settings_selected(app->settings)) { change(app); return; }
    count = settings_rows(&app->settings->model, rows);
    for (i = 0; i < count; i++) if ((size_t)rows[i] == item) app->settings->selected = i;
}

/* ---- what was kept from last time ---------------------------------------------- */

/* A saved setting of the control centre: the first line of its file. */
static bool saved(const char *name, char *out, size_t size) {
    const char *home = getenv("HYDRA_HOME"), *user = getenv("HOME");
    char path[4096];
    FILE *file;
    bool ok;
    if (home && home[0]) text_set(path, sizeof(path), "%s/tui/%s", home, name);
    else if (user && user[0]) text_set(path, sizeof(path), "%s/.hydra/tui/%s", user, name);
    else return false;
    if (!(file = fopen(path, "r"))) return false;
    ok = fgets(out, (int)size, file) != NULL;
    (void)fclose(file);
    if (ok) out[strcspn(out, "\n")] = '\0';
    return ok && out[0];
}

void settings_restore(struct app *app, bool theme) {
    char value[32];
    if (!settings_override(SETTING_THEME) && !theme && saved("theme", value, sizeof(value))) (void)parse_theme(value, &app->theme);
    if (!settings_override(SETTING_MOTION) && saved("motion", value, sizeof(value)) && !strcmp(value, "off")) app->still = true;
    if (saved("pull-requests", value, sizeof(value))) pulls_every(app, value);
}
