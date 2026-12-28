#include "fleet/centre/centre.h"
#include "fleet/cli.h"
#include "fleet/settings/settings.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/upkeep/upkeep.h"
#include "fleet/worktree/worktree.h"
#include "tui/fleet_budget.h"
#include <string.h>

static int refused(const char *option) {
    fprintf(stderr, "Error: unknown TUI option '%s'\nUsage: hydra tui [--capabilities [--json]|--task BRANCH|--view NAME|--location all|local|remote|HOST|--theme NAME|--ascii|--no-color|--no-motion|--set NAME VALUE|--print-keys|--headless-fixture FILE ...]\n", option);
    return 2;
}
int tui_command(int argc, char **argv) {
    static const char *const starts[] = {"--task", "--view", "--theme", "--ascii", "--no-color", "--no-motion", "--location"}; const char *option = argc ? argv[0] : "";
    if (!*option) return tui_run(0, argv);
    for (size_t i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) if (!strcmp(option, starts[i])) return tui_run(argc, argv);
    if (!strcmp(option, "--attach")) return tui_attach(argc - 1, argv + 1);
    if (!strcmp(option, "--headless-fixture")) return tui_become(argc, argv);
    if (!strcmp(option, "--print-keys")) return argc == 1 ? tui_become(argc, argv) : 2;
    return refused(option);
}

/* --- what the control centre asks for --- */

static int capabilities(int argc, char **argv) {
    char path[F_PATH] = ""; bool json = argc == 1 && !strcmp(argv[0], "--json"), found;
    if (argc && !json) return 2;
    if (!(found = tui_find(path))) *path = '\0';
    if (json) {
        printf("{\"schema_version\":1,\"ok\":true,\"command\":\"tui capabilities\",\"data\":{\"default_mode\":\"native\",\"fallback_mode\":\"none\",\"basic\":false,\"native\":%s,\"native_path\":", found ? "true" : "false");
        f_print_json_or_null(path);
        puts(",\"observation\":\"bounded-polling\",\"tmux_control_mode\":false,\"headless_fixture\":true,\"mutation_authority\":\"shell-cli\"}}");
        return 0;
    }
    puts("default mode: native (no fallback)");
    if (found) printf("native TUI: available at %s\n", path);
    else puts("native TUI: unavailable (run make build-tui or install a native artifact)\nwithout it: hydra list and hydra switch still work");
    puts("observation: measured bounded polling; tmux control mode not enabled\nmutations: delegated to the hydra CLI with argv execution");
    return 0;
}
/* --now also waits for a host that is off. */
static int remote_data(int argc, char **argv) {
    if (argc > 1 || (argc && strcmp(argv[0], "--now"))) return 2;
    if (remotes_count()) return f_tui_data(HYDRA_FLEET_TUI_REQUEST_SECONDS, argc == 1);
    puts("HYDRA_FLEET_TUI\t3");
    return 0;
}
static int attention_data(int argc, char **argv) { (void)argv; return argc ? 2 : attention_all_print(); }
/* The private directory for the records of qualifying and enrolling a host. */
static int onboarding_home(int argc, char **argv) {
    char directory[F_PATH]; (void)argv;
    if (argc) return 2;
    if (f_path(directory, sizeof(directory), f_home, "fleet/onboarding") || f_mkdirs(directory)) return 1;
    puts(directory);
    return 0;
}
static int orphan_rows(int argc, char **argv) { return argc ? 2 : leftover_rows_command(argc, argv); }
static int diff_data(int argc, char **argv) { return argc == 1 ? diff_print(argv[0]) : 2; }
static int head_output(int argc, char **argv) { return argc == 1 && *argv[0] ? output_print(argv[0]) : 2; }

typedef int (*reading)(int argc, char **argv);
static reading reading_of(const char *option) {
    static const struct { const char *option; reading run; } readings[] = {
        {"--capabilities", capabilities}, {"--remote-data", remote_data}, {"--attention-data", attention_data}, {"--onboarding-home", onboarding_home},
        {"--orphan-rows", orphan_rows}, {"--diff-data", diff_data}, {"--settings-data", settings_rows_command}, {"--set", settings_set_command}, {"--head-output", head_output}};
    for (size_t i = 0; i < sizeof(readings) / sizeof(readings[0]); i++) if (!strcmp(option, readings[i].option)) return readings[i].run;
    return NULL;
}
bool tui_wants_data(int argc, char **argv) { return argc && reading_of(argv[0]); }
int tui_data_command(int argc, char **argv) { return argc ? reading_of(argv[0])(argc - 1, argv + 1) : 2; }
