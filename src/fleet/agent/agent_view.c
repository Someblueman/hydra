#include "fleet/support/json.h"
#include "fleet/agent/agent.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Read-only projections of one headless agent step for the control centre.
 * Every printed field is single-line text; unknown values print as "-" so a
 * reader can keep unknown distinct from zero. Nothing here is evidence. */

#define VIEW_FIELD 160U
#define VIEW_LINE 400U
#define VIEW_TAIL (64U * 1024U)
#define VIEW_LINES 200U

/* Length of the last complete UTF-8 prefix of text[0..used). */
static size_t view_utf8_boundary(const char *text, size_t used) {
    size_t start = used, need;
    unsigned char lead;
    while (start && ((unsigned char)text[start - 1] & 0xc0U) == 0x80U && used - start < 3) start--;
    if (!start) return used;
    lead = (unsigned char)text[start - 1];
    if (lead < 0xc0U) return used;
    need = lead >= 0xf0U ? 4 : lead >= 0xe0U ? 3 : 2;
    return used - start + 1 >= need ? used : start - 1;
}

/* Copies text as one line: controls become spaces, runs of spaces collapse,
 * and a cut never splits a UTF-8 sequence. */
static void view_clean(char *out, size_t size, const char *text) {
    size_t used = 0;
    bool space = false;
    for (; text && *text && used + 1 < size; text++) {
        unsigned char c = (unsigned char)*text;
        bool blank = c < 32 || c == 127 || c == ' ';
        if (blank && (space || !used)) continue;
        space = blank;
        out[used++] = blank ? ' ' : (char)c;
    }
    used = view_utf8_boundary(out, used);
    while (used && out[used - 1] == ' ') used--;
    out[used] = '\0';
}

static void view_field(struct hydra_text *row, const char *text) {
    char clean[VIEW_FIELD];
    view_clean(clean, sizeof(clean), text);
    hydra_text_add(row, clean[0] ? clean : "-");
}

static void view_integer(struct hydra_text *row, json_object *value) {
    if (json_object_is_type(value, json_type_int) && json_object_get_int64(value) >= 0)
        hydra_text_format(row, "%" PRId64, json_object_get_int64(value));
    else hydra_text_add(row, "-");
}

static void view_cost(struct hydra_text *row, json_object *value) {
    double cost = json_object_get_double(value);
    if ((json_object_is_type(value, json_type_double) || json_object_is_type(value, json_type_int)) && isfinite(cost) && cost >= 0)
        hydra_text_format(row, "%.4f", cost);
    else hydra_text_add(row, "-");
}

/* Observed evidence wins; configuration is labelled as such, never merged. */
const char *agent_receipt_setting(json_object *receipt, const char *configured) {
    const char *observed = f_string(receipt, !strcmp(configured, "model") ? "observed_model" : "observed_reasoning_effort");
    return observed ? observed : f_string(f_field(f_field(receipt, "configuration"), configured), "value");
}
static void view_setting(struct hydra_text *row, json_object *receipt, const char *observed, const char *configured) {
    const char *value = agent_receipt_setting(receipt, configured);
    if (!value) { hydra_text_add(row, "-\t-\t"); return; }
    view_field(row, value); hydra_text_add(row, f_string(receipt, observed) ? "\tobserved\t" : "\tconfigured\t");
}

bool agent_receipt_row(const char *path, struct hydra_text *row) {
    static const char *const numbers[] = {"exit_status", "started_at", "finished_at"}, *const tokens[] = {"input_tokens", "cached_input_tokens", "output_tokens"};
    json_object *receipt = f_read_json(path, AGENT_OUTPUT_LIMIT), *configuration = f_field(receipt, "configuration"), *usage = f_field(receipt, "usage"), *source = f_field(configuration, "model");
    bool known = f_number_is(receipt, "schema_version", 1);
    if (known) {
        view_field(row, f_string(receipt, "profile")); hydra_text_add(row, "\t");
        view_field(row, f_string(receipt, "state")); hydra_text_add(row, "\t");
        for (size_t i = 0; i < 3; i++) { view_integer(row, f_field(receipt, numbers[i])); hydra_text_add(row, "\t"); }
        view_field(row, f_string(f_field(receipt, "probe"), "executable_version")); hydra_text_add(row, "\t");
        view_setting(row, receipt, "observed_model", "model");
        view_setting(row, receipt, "observed_reasoning_effort", "reasoning_effort");
        for (size_t i = 0; i < 3; i++) { view_integer(row, f_field(usage, tokens[i])); hydra_text_add(row, "\t"); }
        view_cost(row, f_field(usage, "cost_usd")); hydra_text_add(row, "\t");
        view_field(row, f_string(source ? source : f_field(configuration, "reasoning_effort"), "source"));
    }
    json_object_put(receipt);
    return known;
}

/* The bounded tail of a regular file, starting at a line boundary. */
static char *view_tail(const char *path) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    struct stat st;
    char *text = NULL;
    off_t start;
    size_t used = 0;
    if (fd < 0) return NULL;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || !(text = calloc(VIEW_TAIL + 1, 1))) { close(fd); return NULL; }
    start = st.st_size > (off_t)VIEW_TAIL ? st.st_size - (off_t)VIEW_TAIL : 0;
    if (lseek(fd, start, SEEK_SET) < 0) { close(fd); free(text); return NULL; }
    while (used < VIEW_TAIL) {
        ssize_t n = read(fd, text + used, VIEW_TAIL - used);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        used += (size_t)n;
    }
    close(fd);
    text[used] = '\0';
    if (start > 0) {
        char *newline = strchr(text, '\n');
        if (newline) memmove(text, newline + 1, strlen(newline + 1) + 1);
    }
    return text;
}

static void view_emit(char lines[][VIEW_LINE], size_t *count, const char *prefix, const char *text) {
    char clean[VIEW_LINE];
    view_clean(clean, sizeof(clean), text);
    if (!clean[0] && !prefix[0]) return;
    if (*count == VIEW_LINES) { memmove(lines[0], lines[1], (VIEW_LINES - 1) * VIEW_LINE); (*count)--; }
    snprintf(lines[(*count)++], VIEW_LINE, "%s%s", prefix, clean);
}

static void view_usage(char *out, size_t size, json_object *usage) {
    json_object *in = f_field(usage, "input_tokens"), *out_tokens = f_field(usage, "output_tokens");
    json_object *cached = f_field(usage, "cached_input_tokens");
    if (!cached) cached = f_field(usage, "cache_read_input_tokens");
    snprintf(out, size, "tokens in %s, cached %s, out %s",
             in ? json_object_get_string(in) : "unknown", cached ? json_object_get_string(cached) : "unknown",
             out_tokens ? json_object_get_string(out_tokens) : "unknown");
}

/* Items whose display is one string member behind a fixed prefix. */
static const char *codex_simple_item(json_object *item, const char *kind, const char **prefix) {
    static const struct { const char *kind, *prefix, *member; } simple[] = {
        {"agent_message", "assistant: ", "text"}, {"reasoning", "thinking: ", "text"},
        {"web_search", "search: ", "query"}, {"error", "error: ", "message"}};
    size_t i;
    for (i = 0; i < sizeof(simple) / sizeof(simple[0]); i++) {
        if (strcmp(kind, simple[i].kind)) continue;
        *prefix = simple[i].prefix;
        return f_string(item, simple[i].member);
    }
    return NULL;
}

static const char *codex_command(json_object *item, char *buffer, size_t size) {
    json_object *code = f_field(item, "exit_code");
    const char *command = f_string(item, "command");
    snprintf(buffer, size, "%s%s%s", command ? command : "command", code ? "  -> exit " : "", code ? json_object_get_string(code) : "");
    return buffer;
}

static const char *codex_tool(json_object *item, char *buffer, size_t size) {
    const char *server = f_string(item, "server"), *tool = f_string(item, "tool");
    snprintf(buffer, size, "%s.%s", server ? server : "tool", tool ? tool : "call");
    return buffer;
}

static void codex_change(char *buffer, size_t size, json_object *change, bool first) {
    size_t used = strlen(buffer);
    const char *path = f_string(change, "path"), *kind = f_string(change, "kind");
    if (used + 1 >= size) return;
    snprintf(buffer + used, size - used, "%s%s%s%s%s", first ? "" : ", ", path ? path : "file",
             kind ? " (" : "", kind ? kind : "", kind ? ")" : "");
}

static const char *codex_changes(json_object *item, char *buffer, size_t size) {
    json_object *changes = f_field(item, "changes");
    size_t i;
    buffer[0] = '\0';
    if (!json_object_is_type(changes, json_type_array)) return buffer;
    for (i = 0; i < json_object_array_length(changes); i++) codex_change(buffer, size, json_object_array_get_idx(changes, i), !i);
    return buffer;
}

static const char *codex_item(json_object *item, char *buffer, size_t size, const char **prefix) {
    const char *kind = f_string(item, "type"), *text;
    *prefix = "";
    if (!kind) return NULL;
    if ((text = codex_simple_item(item, kind, prefix)) || **prefix) return text;
    if (!strcmp(kind, "command_execution")) { *prefix = "$ "; return codex_command(item, buffer, size); }
    if (!strcmp(kind, "file_change")) { *prefix = "edited: "; return codex_changes(item, buffer, size); }
    if (!strcmp(kind, "mcp_tool_call")) { *prefix = "tool: "; return codex_tool(item, buffer, size); }
    *prefix = "event: "; return kind;
}

/* Returns the text to show for one codex event, or NULL to skip it. */
static const char *codex_event(json_object *event, char *buffer, size_t size, const char **prefix) {
    const char *type = f_string(event, "type");
    *prefix = "";
    if (!type) return NULL;
    if (!strcmp(type, "item.completed")) return codex_item(f_field(event, "item"), buffer, size, prefix);
    if (!strcmp(type, "item.started")) {
        const char *text = codex_item(f_field(event, "item"), buffer, size, prefix);
        if (!strcmp(*prefix, "$ ")) { *prefix = "running $ "; return text; }
        return NULL;
    }
    if (!strcmp(type, "thread.started")) { *prefix = "session "; return f_string(event, "thread_id"); }
    if (!strcmp(type, "turn.started")) { *prefix = "turn started"; return ""; }
    if (!strcmp(type, "turn.completed")) { view_usage(buffer, size, f_field(event, "usage")); *prefix = "turn completed: "; return buffer; }
    if (!strcmp(type, "turn.failed") || !strcmp(type, "error")) {
        *prefix = "error: ";
        return f_string(event, "message") ? f_string(event, "message") : f_string(f_field(event, "error"), "message");
    }
    return NULL;
}

static void claude_part(char lines[][VIEW_LINE], size_t *count, json_object *part, bool user) {
    const char *type = f_string(part, "type");
    char buffer[VIEW_LINE];
    if (!type) return;
    if (!strcmp(type, "text") && !user) view_emit(lines, count, "assistant: ", f_string(part, "text"));
    else if (!strcmp(type, "thinking")) view_emit(lines, count, "thinking: ", f_string(part, "thinking"));
    else if (!strcmp(type, "tool_use")) {
        snprintf(buffer, sizeof(buffer), "%s %s", f_string(part, "name") ? f_string(part, "name") : "tool",
                 json_object_to_json_string_ext(f_field(part, "input"), JSON_C_TO_STRING_PLAIN));
        view_emit(lines, count, "tool: ", buffer);
    } else if (!strcmp(type, "tool_result")) view_emit(lines, count, "tool result", "");
}

static void claude_content(char lines[][VIEW_LINE], size_t *count, json_object *content, bool user) {
    size_t i;
    if (!json_object_is_type(content, json_type_array)) return;
    for (i = 0; i < json_object_array_length(content); i++) claude_part(lines, count, json_object_array_get_idx(content, i), user);
}

static bool claude_event(char lines[][VIEW_LINE], size_t *count, json_object *event) {
    const char *type = f_string(event, "type");
    char buffer[VIEW_LINE];
    if (!type) return false;
    if (!strcmp(type, "system")) {
        snprintf(buffer, sizeof(buffer), "%s%s%s", f_string(event, "subtype") ? f_string(event, "subtype") : "system",
                 f_string(event, "model") ? " model " : "", f_string(event, "model") ? f_string(event, "model") : "");
        view_emit(lines, count, "session: ", buffer);
    } else if (!strcmp(type, "assistant") || !strcmp(type, "user"))
        claude_content(lines, count, f_field(f_field(event, "message"), "content"), !strcmp(type, "user"));
    else if (!strcmp(type, "result")) {
        view_emit(lines, count, "result: ", f_string(event, "result"));
        view_usage(buffer, sizeof(buffer), f_field(event, "usage"));
        view_emit(lines, count, "finished: ", buffer);
    } else return false;
    return true;
}

static bool canonical_event(char lines[][VIEW_LINE], size_t *count, json_object *event) {
    const char *type = f_string(event, "type");
    char buffer[VIEW_LINE];
    if (!type || !f_number_is(event, "schema_version", 1)) return false;
    if (!strcmp(type, "result")) view_emit(lines, count, "result: ", f_string(event, "text"));
    else if (!strcmp(type, "observation")) view_emit(lines, count, "status: ", f_string(event, "status"));
    else if (!strcmp(type, "session")) view_emit(lines, count, "session ", f_string(event, "session_id"));
    else if (!strcmp(type, "usage")) { view_usage(buffer, sizeof(buffer), f_field(event, "usage")); view_emit(lines, count, "usage: ", buffer); }
    else view_emit(lines, count, "event: ", type);
    return true;
}

/* One provider line; lines an adapter does not describe are shown raw. */
static void view_line(char lines[][VIEW_LINE], size_t *count, const char *adapter, const char *line) {
    json_object *event = f_parse(line);
    bool shown = false;
    if (event && !strcmp(adapter, "codex-jsonl")) {
        char buffer[VIEW_LINE];
        const char *prefix, *text = codex_event(event, buffer, sizeof(buffer), &prefix);
        if (text) view_emit(lines, count, prefix, text);
        shown = f_string(event, "type") != NULL;
    } else if (event && !strcmp(adapter, "claude-jsonl")) shown = claude_event(lines, count, event) || f_string(event, "type");
    else if (event && !strcmp(adapter, "canonical-jsonl")) shown = canonical_event(lines, count, event);
    if (!shown) view_emit(lines, count, "", line);
    json_object_put(event);
}

/* SOURCE is a profile name, resolved to its declared adapter, or an adapter
 * name itself (such as codex-jsonl). */
static char *view_adapter(const char *source) {
    json_object *profile;
    char *adapter;
    size_t length = strlen(source);
    if (!strcmp(source, "none") || (length > 6 && !strcmp(source + length - 6, "-jsonl"))) return strdup(source);
    profile = agent_profile(source);
    adapter = strdup(f_string(profile, "adapter") ? f_string(profile, "adapter") : "none");
    json_object_put(profile);
    return adapter;
}

bool agent_stream_lines(const char *source, const char *path, size_t limit, struct hydra_text *out) {
    char *text = view_tail(path), *save = NULL, *adapter = text ? view_adapter(source) : NULL; char (*lines)[VIEW_LINE] = adapter ? calloc(VIEW_LINES, VIEW_LINE) : NULL; size_t count = 0; bool readable = lines;
    for (char *line = lines ? strtok_r(text, "\n", &save) : NULL; line; line = strtok_r(NULL, "\n", &save)) view_line(lines, &count, adapter, line);
    for (size_t i = count > limit ? count - limit : 0; i < count; i++) hydra_text_format(out, "%s\n", lines[i]);
    free(lines); free(text); free(adapter);
    return readable;
}

json_object *agent_view_cli(int argc, char **argv) {
    struct hydra_text out = {0}; char *text; bool shown;
    if (argc != 4 || strcmp(argv[0], "stream-view")) return f_error("agent-view", "invalid_input", "use stream-view PROFILE FILE LINES");
    shown = agent_stream_lines(argv[1], argv[2], strtoul(argv[3], NULL, 10), &out);
    if ((text = hydra_text_take(&out)) && shown) fputs(text, stdout);
    shown = shown && text;
    free(text);
    return shown ? NULL : f_error("agent-view", "stream_unavailable", "the live provider output is unavailable");
}
