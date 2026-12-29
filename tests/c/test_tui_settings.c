/* The Settings screen: reading what is set, the words for it, the command
 * that changes each setting, and moving through the list (src/tui/settings*.c). */
#include "../../src/tui/settings.h"
#include "../../src/tui/loop.h"
#include "../../src/tui/observations.h"
#include "../../src/tui/settings_page.h"
#include "../../src/tui/work.h"

static int failures;
static void check(bool ok, const char *name) {
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    failures += !ok;
}

#define HERE "HYDRA_SETTINGS\t1\nV\tagent.heads\tclaude\nV\tlimit.host\t4\nV\tlimit.project\t0\nV\tlimit.disk\t10485760\n" \
    "V\tlimit.queue\t9\nV\tlimit.labels\ta,b\nV\tfrom.later\tx\nQ\tfrom\tlater\nA\theads\tclaude\nA\tsteps\tcodex\n"
#define PROJECT "P\tregistered\tshop\nV\tproject.heads\t\nV\tnotify.waiting\tdesktop 60\nV\tplan.steps\t2\nV\tplan.minutes\t90\n" \
    "L\tplan.tools\tsh\nL\tplan.tools\tgit\nL\tplan.tools\tmake\nL\tplan.protected\tdb/\n"

static bool shows(const struct settings_model *m, enum setting_id id, const char *text) {
    char value[2048];
    settings_value(m, id, value, sizeof(value));
    if (!strcmp(value, text)) return true;
    printf("  %s: '%s', not '%s'\n", settings_table[id].key, value, text);
    return false;
}

static void test_reading(void) {
    static struct settings_model m;
    check(!settings_parse(&m, "") && !settings_parse(&m, "HYDRA_SETTINGS\t2\nEND\n") && !settings_parse(&m, HERE), "a cut document or one of another version is refused");
    check(settings_parse(&m, HERE "END\n") && !m.project && m.agents[AGENTS_HEADS].count == 1U && !strcmp(m.agents[AGENTS_STEPS].name[0], "codex"),
          "rows this version does not know are passed over");
    check(settings_parse(&m, HERE PROJECT "END\n") && m.registered && !strcmp(m.project_name, "shop") && m.tools.count == 3U && m.protect.count == 1U,
          "the project's settings and lists are read");
}

static void test_words(void) {
    static struct settings_model m;
    (void)settings_parse(&m, HERE PROJECT "END\n");
    check(shows(&m, SETTING_HEADS, "claude") && shows(&m, SETTING_STEPS, "the plan's author") && shows(&m, SETTING_REVIEW, "nobody") &&
          shows(&m, SETTING_PROJECT_HEADS, "as everywhere (claude)") && shows(&m, SETTING_PROJECT_STEPS, "as everywhere"), "who works when nobody was chosen");
    check(shows(&m, SETTING_HOST_LIMIT, "4") && shows(&m, SETTING_PROJECT_LIMIT, "no limit") && shows(&m, SETTING_DISK, "10 GB"), "limits in words and GB");
    copy_text(m.value[SETTING_DISK], sizeof(m.value[0]), "524288");
    check(shows(&m, SETTING_DISK, "512 MB"), "a limit set in a terminal to less than a GB is not rounded away");
    check(shows(&m, SETTING_WAITING, "on") && shows(&m, SETTING_TURN, "off") && shows(&m, SETTING_MOTION, "on") && shows(&m, SETTING_THEME, "dark") &&
          shows(&m, SETTING_PULLS, "every minute"), "switches and choices, also those nobody made");
    check(shows(&m, SETTING_PHONE, "off"), "alerts on the phone are off");
    copy_text(m.value[SETTING_PHONE], sizeof(m.value[0]), "https://ntfy.sh/a");
    check(shows(&m, SETTING_PHONE, "on, https://ntfy.sh/a"), "and show their address when on");
    copy_text(m.value[SETTING_PULLS], sizeof(m.value[0]), "45");
    check(shows(&m, SETTING_PULLS, "every 45 seconds") && shows(&m, SETTING_TOOLS, "sh, git, make") && shows(&m, SETTING_PROTECTED, "db/"), "another interval, and lists");
    check(settings_untouched(&m, SETTING_TOOLS) && !settings_untouched(&m, SETTING_PROTECTED) && settings_untouched(&m, SETTING_PLAN_STEPS) &&
          !settings_untouched(&m, SETTING_PLAN_MINUTES), "defaults are told from choices");
    m.value[SETTING_PLAN_STEPS][0] = '\0';
    check(shows(&m, SETTING_TOOLS, "unknown") && shows(&m, SETTING_REVIEW, "unknown"), "a plan policy that cannot be read is not shown as empty");
}

static bool runs(const struct settings_model *m, enum setting_id id, const char *value, bool remove, const char *line) {
    struct settings_command c;
    char text[512] = "";
    size_t i;
    settings_command(&c, "hydra", m, id, value, remove);
    for (i = 0; c.argv[i]; i++) text_append(text, sizeof(text), "%s%s", i ? " " : "", c.argv[i]);
    if (!strcmp(text, line)) return true;
    printf("  '%s', not '%s'\n", text, line);
    return false;
}

static void test_commands(void) {
    static struct settings_model m;
    (void)settings_parse(&m, HERE PROJECT "END\n");
    check(runs(&m, SETTING_HEADS, "codex", false, "hydra agent default codex") && runs(&m, SETTING_STEPS, "", false, "hydra agent default off --steps") &&
          runs(&m, SETTING_PROJECT_STEPS, "codex", false, "hydra agent default codex --steps --project"), "agents");
    check(runs(&m, SETTING_PROJECT_LIMIT, "2", false, "hydra admission configure 4 2 10485760 9 a,b") &&
          runs(&m, SETTING_DISK, "3", false, "hydra admission configure 4 0 3145728 9 a,b"), "one run limit keeps the others");
    check(runs(&m, SETTING_WAITING, "on", false, "hydra notify enable lifecycle.waiting") && runs(&m, SETTING_TURN, "", false, "hydra notify disable lifecycle.turn-ended"), "notifications");
    check(runs(&m, SETTING_PHONE, "on", false, "hydra notify phone on") && runs(&m, SETTING_PHONE, "", false, "hydra notify phone off"), "alerts on the phone");
    check(runs(&m, SETTING_PHONE_PAGE, "on", false, "hydra phone start") && runs(&m, SETTING_PHONE_PAGE, "", false, "hydra phone stop"), "the page for the phone");
    check(runs(&m, SETTING_REVIEW, "", false, "hydra plan policy --review off") && runs(&m, SETTING_PLAN_HEADS, "8", false, "hydra plan policy --heads 8") &&
          runs(&m, SETTING_TOOLS, "npm", false, "hydra plan policy --allow-tool npm") && runs(&m, SETTING_TOOLS, "sh", true, "hydra plan policy --remove-tool sh") &&
          runs(&m, SETTING_PROTECTED, "db/", true, "hydra plan policy --unprotect db/"), "plans");
    check(runs(&m, SETTING_THEME, "light", false, "hydra tui --set theme light") && runs(&m, SETTING_MOTION, "", false, "hydra tui --set motion default"), "the control centre");
}

static bool load(struct app *app, const char *text) {
    char path[] = "/tmp/hydra-settings.XXXXXX";
    int fd = mkstemp(path);
    bool ok = fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text) && close(fd) == 0 && settings_load(app, path);
    (void)unlink(path);
    return ok;
}

static void test_screen(void) {
    struct app *app = calloc(1U, sizeof(*app));
    if (!app) { check(false, "memory"); return; }
    app->cols = 140; app->rows = 40; app->view = 7; app->running = true;
    headless_key(app, '5');
    check(app->view == VIEW_SETTINGS && !settings_applies(app), "5 opens Settings");
    headless_key(app, '\r');
    check(load(app, HERE PROJECT "END\n") && settings_selected(app->settings) == SETTING_HEADS, "the first setting is selected");
    headless_key(app, 'k'); headless_key(app, 'j'); headless_key(app, 'j');
    check(settings_selected(app->settings) == SETTING_HOST_LIMIT, "j and k select");
    settings_click(app, SETTING_PUSH, 0);
    check(settings_selected(app->settings) == SETTING_PUSH, "a click selects");
    headless_key(app, 'j');
    check(settings_selected(app->settings) == SETTING_PUSH, "the last setting is the end");
    check(load(app, HERE "END\n") && settings_selected(app->settings) == SETTING_HEADS, "a selection whose project is gone goes to the first");
    settings_click(app, SETTING_THEME, 0);
    check(load(app, HERE PROJECT "END\n") && settings_selected(app->settings) == SETTING_THEME, "one that is still there stays");
    check(!load(app, "HYDRA_SETTINGS\t1\n") && settings_applies(app) && settings_selected(app->settings) == SETTING_THEME, "a failed read keeps what was read");
    headless_key(app, '1');
    check(app->view == 7, "1 goes back to Work");
    native_workspace_destroy(app);
    native_observations_destroy(app);
    check(!app->settings, "it is freed with the other observations");
    frame_free(app);
    free(app);
}

static void test_restore(void) {
    struct app *app = calloc(1U, sizeof(*app));
    char home[] = "/tmp/hydra-settings.XXXXXX", path[128];
    FILE *file;
    if (!app || !mkdtemp(home)) { check(false, "memory"); free(app); return; }
    app->theme = 1;
    (void)setenv("HYDRA_HOME", home, 1); (void)unsetenv("HYDRA_TUI_THEME"); (void)unsetenv("HYDRA_TUI_MOTION");
    settings_restore(app, false);
    check(app->theme == 1 && !app->still && !app->pulls_seconds, "nothing saved changes nothing");
    snprintf(path, sizeof(path), "%s/tui", home); (void)mkdir(path, 0700);
    snprintf(path, sizeof(path), "%s/tui/theme", home);
    if ((file = fopen(path, "w")) != NULL) { fputs("light\n", file); (void)fclose(file); }
    settings_restore(app, true);
    check(app->theme == 1, "an option goes before the saved colours");
    settings_restore(app, false);
    check(app->theme == 2, "the saved colours are used");
    (void)unlink(path); snprintf(path, sizeof(path), "%s/tui", home); (void)rmdir(path); (void)rmdir(home);
    free(app);
}

int main(void) {
    test_reading();
    test_words();
    test_commands();
    test_screen();
    test_restore();
    return failures ? 1 : 0;
}
