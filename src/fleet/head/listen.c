#include "fleet/head/start.h"
#include "fleet/head/helper.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>

#define SETTINGS "claude-settings.json"
#define STATUS_LINE "claude-status-line"
#define PLUGIN "opencode-plugin.js"
/* The oldest Claude Code that takes every hook below. One that does not know
 * the name of a hook refuses the file or stops at a warning. */
static const int hooks_since[3] = {2, 1, 0}, interrupt_since[3] = {2, 1, 335};

static bool set(const char *name) { const char *value = getenv(name); return value && *value; }
enum listen listen_how(const struct start *start) {
    static const char *const print[] = {"codex", "copilot", "agy", "gemini", NULL}; const struct profile *profile = &start->profile;
    if (!profile->agent || start->headless || set("HYDRA_NO_AGENT_HOOKS")) return LISTEN_NOT;
    if (profile->own || f_listed(print, profile->name)) return LISTEN_OUTPUT;
    if (!strcmp(profile->name, "claude")) return profile_at_least(profile, hooks_since) ? LISTEN_HOOKS : LISTEN_NOT;
    /* The variable is the only way to add a plugin to one session. */
    return !strcmp(profile->name, "opencode") && !set("OPENCODE_CONFIG_CONTENT") ? LISTEN_PLUGIN : LISTEN_NOT;
}

/* --- texts --- */

static void add_quoted(struct hydra_text *text, const char *value) {
    char *quoted = f_quote(value);
    if (quoted) hydra_text_add(text, quoted); else text->failed = true;
    free(quoted);
}
/* A JSON string, and text is no more. */
static void add_json(struct hydra_text *out, struct hydra_text *text) {
    char *value = hydra_text_take(text);
    if (value) f_add_json(out, value); else out->failed = true;
    free(value);
}
/* How an agent calls this Hydra, whatever its environment. */
static void add_hydra(struct hydra_text *text) {
    hydra_text_add(text, "HYDRA_HOME="); add_quoted(text, f_home);
    hydra_text_add(text, " HYDRA_STATE_V2_ROOT="); add_quoted(text, f_state_root());
    hydra_text_add(text, " "); add_quoted(text, f_hydra);
}
static bool save(const struct start *start, const char *name, struct hydra_text *text) {
    char path[F_PATH], *whole = hydra_text_take(text); bool saved = whole && !f_path(path, sizeof(path), start->record, name) && !f_write(path, whole, strlen(whole), true);
    free(whole);
    return saved;
}

/* --- Claude Code: hooks --- */

/* The hooks run beside the user's own. What one for a permission prints is the
 * answer that hydra reply gave, for which it stays while the prompt is open: a
 * week at most. A finished tool matters only while something waits, and tools
 * finish often: the shell looks before it starts Hydra. */
enum call { CALL_TELL, CALL_ASK, CALL_TURN, CALL_WAITING };
static void add_call(struct hydra_text *text, const struct start *start, enum call call) {
    static const char *const ends[] = {" >/dev/null 2>&1 || :", " request 2>/dev/null || :", " request >/dev/null 2>&1 || :", " >/dev/null 2>&1 || :"};
    char waiting[F_PATH];
    if (f_path(waiting, sizeof(waiting), start->record, "waiting")) { text->failed = true; return; }
    if (call == CALL_WAITING) { hydra_text_add(text, "[ ! -s "); add_quoted(text, waiting); hydra_text_add(text, " ] || "); }
    add_hydra(text);
    hydra_text_format(text, " adapter claude-hook %s %s %s%s", start->head.project, start->head.id, start->instance, ends[call]);
}
static void add_hooks(struct hydra_text *out, const struct start *start) {
    static const struct { const char *event; enum call call; long seconds; } hooks[] = {
        {"PermissionRequest", CALL_ASK, 604800}, {"Notification", CALL_TELL, 10}, {"Stop", CALL_TURN, 10}, {"UserPromptSubmit", CALL_TELL, 10},
        {"SessionEnd", CALL_TELL, 10}, {"PostToolUse", CALL_WAITING, 10}, {"PostToolUseFailure", CALL_WAITING, 10}, {"Interrupt", CALL_TELL, 10}};
    size_t count = sizeof(hooks) / sizeof(*hooks) - (profile_at_least(&start->profile, interrupt_since) ? 0 : 1);
    for (size_t i = 0; i < count; i++) {
        struct hydra_text command = {0};
        add_call(&command, start, hooks[i].call);
        hydra_text_format(out, "%s\"%s\":[{\"hooks\":[{\"type\":\"command\",\"command\":", i ? "," : "", hooks[i].event);
        add_json(out, &command);
        hydra_text_format(out, ",\"timeout\":%ld}]}]", hooks[i].seconds);
    }
}

/* --- Claude Code: a status line --- */

/* Claude Code tells the limits of the account only to its status line. This one
 * keeps them (src/hydra_usage.c), then runs the one of the user's settings. */
static bool save_status_line(const struct start *start, const char *core) {
    struct hydra_text text = {0}; char limits[F_PATH], project[F_PATH];
    if (f_path(limits, sizeof(limits), f_home, "limits") || f_path(project, sizeof(project), start->tree, ".claude")) return false;
    hydra_text_add(&text, "#!/bin/sh\n# Written by Hydra: keeps the limits Claude Code reports, then runs the status\n# line of the user's own settings.\ncore=");
    add_quoted(&text, core); hydra_text_add(&text, " limits="); add_quoted(&text, limits); hydra_text_add(&text, " project="); add_quoted(&text, project);
    hydra_text_add(&text, "\ninput=\"$(cat)\"\n"
        "rows=\"$({ printf '%s\\n' \"$input\" | \"$core\" agent-limits claude\n"
        "    [ -L \"$limits/claude\" ] || cat \"$limits/claude\"; } 2>/dev/null | \"$core\" agent-limits merge 2>/dev/null)\"\n"
        "if [ -n \"$rows\" ] && [ ! -L \"$limits\" ]; then\n"
        "    umask 077\n"
        "    mkdir -p \"$limits\" && printf '%s\\n' \"$rows\" > \"$limits/claude.$$\" && mv -f \"$limits/claude.$$\" \"$limits/claude\"\n"
        "fi\n"
        "own=\"$(\"$core\" claude-status-line command \"$project/settings.local.json\" \"$project/settings.json\" \"${CLAUDE_CONFIG_DIR:-$HOME/.claude}/settings.json\" 2>/dev/null)\"\n"
        "[ -z \"$own\" ] || printf '%s\\n' \"$input\" | sh -c \"$own\"\n");
    return save(start, STATUS_LINE, &text);
}
/* How the user's own status line is shown, such as its padding. */
static char *status_line_options(const struct start *start, char *core) {
    const char *own = getenv("CLAUDE_CONFIG_DIR"), *home = getenv("HOME"); char local[F_PATH], shared[F_PATH], user[F_PATH];
    char *argv[] = {core, (char *)"claude-status-line", (char *)"options", local, shared, user, NULL}; bool set_there = own && *own;
    if (f_format(local, sizeof(local), "%s/.claude/settings.local.json", start->tree) || f_format(shared, sizeof(shared), "%s/.claude/settings.json", start->tree)) return NULL;
    if (f_format(user, sizeof(user), "%s%s/settings.json", set_there ? own : home ? home : "", set_there ? "" : "/.claude")) return NULL;
    return f_answer_line(argv);
}
static void add_status_line(struct hydra_text *out, const struct start *start) {
    char core[F_PATH], path[F_PATH], *options; struct hydra_text command = {0};
    if (!helper_find("hydra-core", "HYDRA_CORE", core) || !save_status_line(start, core) || f_path(path, sizeof(path), start->record, STATUS_LINE)) return;
    options = status_line_options(start, core);
    hydra_text_add(&command, "sh "); add_quoted(&command, path);
    hydra_text_add(out, ",\"statusLine\":{\"type\":\"command\",\"command\":"); add_json(out, &command);
    hydra_text_format(out, "%s}", options ? options : "");
    free(options);
}
const char *listen_settings(const struct start *start, char path[F_PATH]) {
    return listen_how(start) == LISTEN_HOOKS && !f_path(path, F_PATH, start->record, SETTINGS) ? path : NULL;
}
static bool save_settings(const struct start *start) {
    struct hydra_text text = {0};
    hydra_text_add(&text, "{\"hooks\":{"); add_hooks(&text, start); hydra_text_add(&text, "}");
    add_status_line(&text, start); hydra_text_add(&text, "}\n");
    return save(start, SETTINGS, &text);
}

/* --- OpenCode: a plugin --- */

/* It runs beside the user's own plugins and keeps one Hydra process, which gets
 * the lines on its standard input. Every failure is swallowed: a report must not
 * disturb the agent. In parts, because C99 promises no longer strings. */
static const char *const plugin[] = {
    "export const HydraStatus = async () => {\n"
    "  let child, turn = \"\", stopped = false;\n"
    "  const subagents = new Set();\n"
    "  const send = (state, kind, id, detail) => {\n"
    "    try {\n"
    "      if (!child) {\n"
    "        child = spawn(hydra, args, { detached: true, stdio: [\"pipe\", \"ignore\", \"ignore\"], env: { ...process.env, ...roots } });\n"
    "        child.on(\"error\", () => {});\n"
    "        child.stdin.on(\"error\", () => {});\n"
    "        child.unref();\n"
    "      }\n"
    "      const text = String(detail || \"-\").slice(0, 1000).replace(/[\\u0000-\\u001f\\u007f-\\u009f]+/g, \" \");\n"
    "      child.stdin.write([state, kind || \"-\", id || \"-\", text].join(\"\\t\") + \"\\n\");\n"
    "    } catch {}\n"
    "  };\n",
    "  const handle = ({ type, properties: p }) => {\n"
    "    switch (type) {\n"
    "      case \"session.created\":\n"
    "        if (p.info?.parentID) subagents.add(p.info.id);\n"
    "        break;\n"
    "      case \"permission.asked\":\n"
    "        send(\"blocked\", \"permission\", p.id, `${p.permission}: ${p.metadata?.command || p.metadata?.filepath || (p.patterns || []).join(\" \")}`);\n"
    "        break;\n"
    "      case \"question.asked\":\n"
    "        send(\"blocked\", \"question\", p.id, p.questions?.[0]?.question);\n"
    "        break;\n"
    "      case \"permission.replied\":\n"
    "      case \"question.replied\":\n"
    "      case \"question.rejected\":\n"
    "        stopped = type === \"question.rejected\" || p.reply === \"reject\";\n"
    "        send(\"clear\", \"-\", p.requestID || p.permissionID);\n"
    "        break;\n",
    "      case \"session.error\":\n"
    "        if (!subagents.has(p.sessionID)) stopped = p.error?.name === \"MessageAbortedError\";\n"
    "        break;\n"
    "      case \"session.status\":\n"
    "        if (subagents.has(p.sessionID) || p.status?.type === \"idle\" || turn === \"working\") break;\n"
    "        turn = \"working\"; stopped = false;\n"
    "        send(\"working\");\n"
    "        break;\n"
    "      case \"session.idle\":\n"
    "        if (subagents.has(p.sessionID) || turn !== \"working\") break;\n"
    "        turn = \"idle\";\n"
    "        send(stopped ? \"idle\" : \"done\");\n"
    "        break;\n"
    "    }\n"
    "  };\n"
    "  return { event: async ({ event }) => { try { handle(event); } catch {} } };\n"
    "};\n"};
static bool save_plugin(const struct start *start) {
    struct hydra_text text = {0};
    hydra_text_add(&text, "// Written by hydra spawn: tells Hydra what this head waits for.\nimport { spawn } from \"node:child_process\";\nconst hydra = ");
    f_add_json(&text, f_hydra);
    hydra_text_format(&text, ";\nconst args = [\"adapter\", \"agent-status\", \"opencode\", \"%s\", \"%s\", \"%s\"];\nconst roots = { HYDRA_HOME: ", start->head.project, start->head.id, start->instance);
    f_add_json(&text, f_home); hydra_text_add(&text, ", HYDRA_STATE_V2_ROOT: "); f_add_json(&text, f_state_root()); hydra_text_add(&text, " };\n");
    for (size_t i = 0; i < sizeof(plugin) / sizeof(*plugin); i++) hydra_text_add(&text, plugin[i]);
    return save(start, PLUGIN, &text);
}
/* The path in a file: URL. */
static void add_url_path(struct hydra_text *text, const char *path) {
    for (; *path; path++) hydra_text_format(text, strchr("% #?", *path) ? "%%%02X" : "%c", (unsigned char)*path);
}
static void add_plugin_config(struct hydra_text *line, const struct start *start) {
    struct hydra_text url = {0}, config = {0}; char *value;
    hydra_text_add(&url, "file://"); add_url_path(&url, start->record); hydra_text_add(&url, "/" PLUGIN);
    hydra_text_add(&config, "{\"plugin\":["); add_json(&config, &url); hydra_text_add(&config, "]}");
    value = hydra_text_take(&config);
    hydra_text_add(line, "env OPENCODE_CONFIG_CONTENT=");
    if (value) add_quoted(line, value); else line->failed = true;
    free(value);
}

/* --- all of them --- */

char *listen_command(const struct start *start, char *command) {
    struct hydra_text line = {0}; enum listen how = listen_how(start);
    if (!command) return NULL;
    if (how == LISTEN_PLUGIN) add_plugin_config(&line, start);
    /* Its agent asks the terminal first, and tmux does not answer. */
    else if (how == LISTEN_OUTPUT && !strcmp(start->profile.name, "agy") && !set("AGY_CLI_OSC7501")) hydra_text_add(&line, "env AGY_CLI_OSC7501=on");
    else return command;
    hydra_text_add(&line, " "); hydra_text_add(&line, command);
    free(command);
    return hydra_text_take(&line);
}
bool listen_prepare(const struct start *start) {
    enum listen how = listen_how(start);
    return how == LISTEN_HOOKS ? save_settings(start) : how != LISTEN_PLUGIN || save_plugin(start);
}
/* tmux gives Hydra a copy of what the terminal shows; it expands formats and
 * dates in the command. */
static char *reader(const struct start *start) {
    struct hydra_text plain = {0}, line = {0}; char *command;
    hydra_text_add(&plain, "exec env "); add_hydra(&plain);
    hydra_text_format(&plain, " adapter agent-output %s %s %s %s >/dev/null 2>&1", start->profile.name, start->head.project, start->head.id, start->instance);
    if (!(command = hydra_text_take(&plain))) return NULL;
    for (const char *at = command; *at; at++) hydra_text_format(&line, *at == '#' || *at == '%' ? "%c%c" : "%c", *at, *at);
    free(command);
    return hydra_text_take(&line);
}
char *listen_line(const struct start *start) {
    struct hydra_text line = {0}; char *command;
    if (listen_how(start) != LISTEN_OUTPUT) return calloc(1, 1);
    if (!(command = reader(start))) return NULL;
    /* It is there before the agent, so no report is missed. */
    hydra_text_add(&line, "tmux pipe-pane -O -t \"$TMUX_PANE\" "); add_quoted(&line, command); hydra_text_add(&line, " 2>/dev/null || :\n");
    free(command);
    return hydra_text_take(&line);
}
void listen_attach(const struct start *start) {
    char target[F_TMUX_TARGET], *command = listen_how(start) == LISTEN_OUTPUT ? reader(start) : NULL;
    if (command && terminal_target(start->session, "0.0", target)) (void)terminal_do((const char *const[]){"pipe-pane", "-O", "-t", target, command, NULL});
    free(command);
}
