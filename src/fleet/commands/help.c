#include "fleet/commands/commands.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* What `hydra help` says around the commands, and what a bare `hydra` says. */
static const char help_start[] =
    "hydra - Manage parallel AI coding sessions with optional tmux and git worktrees\n\n"
    "Usage: hydra <command> [options]\n\n"
    "Commands:\n";
static const char *const help_end[] = {
    "\n"
    "Options:\n"
    "  -h, --help        Show this help message\n"
    "\n"
    "Examples:\n"
    "  hydra init --no-agent --trust            # After reviewing repository configuration\n"
    "  hydra spawn feature-x --profile codex --prompt \"Add tests\"\n"
    "  hydra spawn scratch --no-agent          # Plain shell head\n"
    "  hydra list                              # Inspect active heads\n"
    "  hydra exec --branch feature-x -- make test\n"
    "  hydra send feature-x \"Please review the failing test\"  # Queue an inbox message\n"
    "  hydra recv --peek                        # Read from inside the receiving head\n"
    "  hydra diff feature-x --stat\n"
    "  hydra gate run feature-x --name tests -- make test\n"
    "  hydra kill feature-x                    # After preserving the work you need\n"
    "\n"
    "Terminal inactivity is an observation, not task completion. Use lifecycle/outcome\n"
    "records for declared outcomes and exec/gate results for command verification.\n"
    "See docs/USAGE.md for grouped command recipes and expert terminal utilities.\n"
    "\n",
    "Environment:\n"
    "  HYDRA_HOME        Directory for runtime files (default: ~/.hydra)\n"
    "  HYDRA_SKIP_AI     Non-interactive shell-only default\n"
    "  HYDRA_NO_AGENT_HOOKS  Set to 1 to start agents without what makes them\n"
    "                      report when they wait for you\n"
    "  HYDRA_ROOT        Override hydra installation path (for library discovery)\n"
    "  HYDRA_DASHBOARD_PANES_PER_SESSION  Panes per session for dashboard (1, N, or all)\n"
    "  HYDRA_ADMISSION_QUEUE_SECONDS  Admission wait deadline (default: 60); also\n"
    "                      bounds an execution's wait for the busy admission lock\n"
    "  HYDRA_ADMISSION_LABELS  Comma-separated required host labels\n"
    "  HYDRA_SKIP_SETUP  Set to 1 to skip environment setup commands\n"
    "  HYDRA_SETUP_CONTINUE  Set to 1 to continue spawn even if setup fails\n"
    "  HYDRA_CORE        Explicit optional hydra-core executable\n"
    "  HYDRA_CORE_TIMEOUT_SECONDS  Native handshake/command timeout (default: 2)\n"
    "  HYDRA_TUI_BIN     Explicit optional hydra-tui executable\n"};
static const char help_short[] =
    "hydra — run coding agents on isolated branches from one control centre.\n"
    "Run 'hydra' inside a repository to start.\n\n"
    "Usage: hydra <command> [options]\n\n"
    "Common commands:\n"
    "  init              Prepare this repository (identity, trust, agent profile)\n"
    "  spawn <branch>    Start an agent on a new branch in its own worktree\n"
    "  list              Show heads: branch, agent, session state, reported outcome, age\n"
    "  status            Show health of every head\n"
    "  switch [branch]   Attach to a head's terminal\n"
    "  kill <branch>     Remove a head (closes its terminal and worktree; keeps the branch)\n"
    "  tui               Open the control centre\n"
    "  doctor            Check the install, dependencies, and first-run readiness\n"
    "  agent             Inspect or probe coding-agent profiles\n"
    "  workflow          Run or inspect finite, recoverable workflows\n\n"
    "Run 'hydra help' for the full command list, or 'hydra <command> --help'.\n";

/* Everything below the first line of a command starts in this column. */
#define COLUMN 20

static void add_lines(struct hydra_text *out, const char *lines) {
    while (*lines) {
        size_t length = strcspn(lines, "\n");
        hydra_text_format(out, "%*s%.*s\n", COLUMN, "", (int)length, lines);
        lines += length + (lines[length] == '\n');
    }
}
/* "  -l, --layout <layout>    Apply tmux layout" */
static void add_option(struct hydra_text *out, const struct command_option *option) {
    struct hydra_text left = {0}; const char *names = option->names, *name; size_t length;
    while ((name = option_name(&names, &length))) hydra_text_format(&left, "%s%.*s", left.length ? ", " : "", (int)length, name);
    if (option->value) hydra_text_format(&left, " <%s>", option->value);
    if (left.failed) out->failed = true;
    else hydra_text_format(out, "%*s  %-26s %s\n", COLUMN, "", left.bytes, option->about);
    hydra_text_free(&left);
}
static void add_command(struct hydra_text *out, const struct command_entry *entry) {
    struct hydra_text left = {0};
    hydra_text_format(&left, "%s%s%s", entry->name, entry->argument ? " " : "", entry->argument ? entry->argument : "");
    if (left.failed) { out->failed = true; return; }
    hydra_text_format(out, "  %-17s %s\n", left.bytes, entry->about);
    hydra_text_free(&left);
    add_lines(out, entry->more ? entry->more : "");
    if (!entry->options || entry->own_help || entry->options_in_more) return;
    hydra_text_format(out, "%*sOptions:\n", COLUMN, "");
    for (const struct command_option *option = entry->options; option->names; option++) add_option(out, option);
}
static const struct command_entry *command_named(const char *name) {
    const struct command_entry *entry = command_table;
    while (entry->name && strcmp(entry->name, name)) entry++;
    return entry->name ? entry : NULL;
}
static int show(struct hydra_text *text) {
    char *all = hydra_text_take(text);
    if (!all) { fputs("Error: not enough memory\n", stderr); return 1; }
    fputs(all, stdout);
    free(all);
    return 0;
}

/* help [--short | COMMAND]; 3 when COMMAND answers --help itself. */
int help_command(int argc, char **argv) {
    struct hydra_text text = {0}; const struct command_entry *entry;
    if (argc && !strcmp(argv[0], "--short")) { fputs(help_short, stdout); return 0; }
    if (argc) {
        if (!(entry = command_named(argv[0])) || entry->own_help) return COMMAND_HELP_OWN;
        hydra_text_format(&text, "Usage: hydra %s [options]\n\n", entry->name);
        add_command(&text, entry);
        hydra_text_add(&text, "\nRun 'hydra help' for the full command list.\n");
        return show(&text);
    }
    hydra_text_add(&text, help_start);
    for (entry = command_table; entry->name; entry++) add_command(&text, entry);
    for (size_t i = 0; i < sizeof(help_end) / sizeof(help_end[0]); i++) hydra_text_add(&text, help_end[i]);
    return show(&text);
}

int completion_command(int argc, char **argv) {
    static const struct { const char *shell; void (*write)(struct hydra_text *out); } shells[] = {
        {"bash", completion_bash}, {"zsh", completion_zsh}, {"fish", completion_fish}};
    const char *shell = argc && *argv[0] ? argv[0] : "bash"; struct hydra_text text = {0};
    for (size_t i = 0; i < sizeof(shells) / sizeof(shells[0]); i++)
        if (!strcmp(shell, shells[i].shell)) { shells[i].write(&text); return show(&text); }
    fprintf(stderr, "Error: Unknown shell '%s'\nSupported shells: bash, zsh, fish\n", shell);
    return 1;
}
