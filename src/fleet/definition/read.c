#include "fleet/definition/definition.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/workflow/workflow_drive.h"
#include <stdlib.h>
#include <string.h>

#define LOWER "abcdefghijklmnopqrstuvwxyz"
#define LETTERS LOWER "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
#define DIGITS "0123456789"

const char *const definition_args[ARG_COUNT] = {"head", "branch", "group", "profile", "command", "message", "name", "by", "reason", "completion_policy", "timeout",
    "force", "allow_shell", "prompt_file", "prompt_input", "result_file", "requires", "resume_from", "task_input", "source_step", "terminal_mode", "argv"};
static const char *const step_fields[FIELD_COUNT] = {"id", "kind", "needs", "retry", "retry_backoff", "retry_on", "idempotent"};

/* --- what is wrong --- */

static bool note(struct definition *definition, const char *field, const char *format, va_list values) {
    struct hydra_text text = {0};
    if (definition->error) return false;
    hydra_text_format(&text, "Error: %s: %s: ", definition->file, field);
    hydra_text_values(&text, format, values);
    definition->error = hydra_text_take(&text);
    if (!definition->error) definition->error = strdup("Error: out of memory");
    return false;
}
bool definition_refuse(struct definition *definition, const char *field, const char *format, ...) {
    va_list values;
    va_start(values, format);
    (void)note(definition, field, format, values);
    va_end(values);
    return false;
}
bool definition_refuse_step(struct definition *definition, const struct definition_step *step, const char *part, const char *format, ...) {
    struct hydra_text text = {0}; char *field; va_list values;
    hydra_text_format(&text, "steps[%s]%s", step->id, part);
    field = hydra_text_take(&text);
    va_start(values, format);
    (void)note(definition, field ? field : "steps", format, values);
    va_end(values);
    free(field);
    return false;
}
char *definition_keep(struct definition *definition, char *text) {
    static char none[1];
    if (text && !wdr_grow((void **)&definition->texts, &definition->text_room, definition->text_count, sizeof(*definition->texts))) return definition->texts[definition->text_count++] = text;
    free(text);
    (void)definition_refuse(definition, "file", "out of memory");
    return none;
}

/* --- values --- */

/* What is read now: the field that a broken rule is about. */
struct reader { struct definition *definition; const char *field; size_t line; int section; bool in_args, has_version, has_resource[2], has_parallelism, has_description, has_data; };

static bool wrong(struct reader *reader, const char *message) { return definition_refuse(reader->definition, reader->field, "%s", message); }
static bool one_of(char letter, const char *set) { return letter && strchr(set, letter); }
static char *trim(char *text) {
    size_t length;
    text += strspn(text, " ");
    for (length = strlen(text); length && text[length - 1] == ' '; length--) text[length - 1] = '\0';
    return text;
}
bool definition_id(const char *text) {
    size_t length = strlen(text);
    if (!length || length > 64 || !one_of(*text, LOWER) || strspn(text, LOWER DIGITS "-_") != length) return false;
    for (size_t i = 1; i < length; i++) if (one_of(text[i], "-_") && !one_of(text[i + 1], LOWER DIGITS)) return false;
    return true;
}
/* Anchors, aliases, tags and maps. */
static bool unsupported_scalar(const char *text) {
    if (one_of(*text, "&*!") || strpbrk(text, "{}")) return true;
    for (; *text; text++) if (*text == ' ' && one_of(text[1], "&*!") && one_of(text[2], LETTERS DIGITS "_-")) return true;
    return false;
}
/* A plain or quoted value, taken out of text in place. */
static bool scalar(struct reader *reader, char *text, char **value) {
    size_t length;
    text = trim(text); length = strlen(text);
    if (!length) return wrong(reader, "value is required");
    if (unsupported_scalar(text)) return wrong(reader, "unsupported YAML construct");
    if (one_of(*text, "\"'")) {
        if (length < 2 || text[length - 1] != *text) return wrong(reader, "unterminated quoted scalar");
        text[length - 1] = '\0';
        if (*text == '"' && strchr(text, '\\')) return wrong(reader, "escape sequences are unsupported");
        text++;
    }
    *value = text;
    return true;
}
static bool kept_scalar(struct reader *reader, char *text, char **value) {
    if (!scalar(reader, text, &text)) return false;
    *value = definition_keep(reader->definition, strdup(text));
    return true;
}
static bool number(struct reader *reader, const char *text, long least, long most, long *value) {
    size_t length = strlen(text), zeros = strspn(text, "0");
    bool good = length && strspn(text, DIGITS) == length && length - zeros < 10;
    *value = good ? strtol(text, NULL, 10) : 0;
    return (good && *value >= least && *value <= most) || definition_refuse(reader->definition, reader->field, "must be an integer from %ld to %ld", least, most);
}
static bool boolean(struct reader *reader, char *text, char **value) {
    if (!kept_scalar(reader, text, value)) return false;
    return !strcmp(*value, "true") || !strcmp(*value, "false") || wrong(reader, "must be true or false");
}
static bool list_item(struct reader *reader, char *text, bool ids, struct hydra_text *out, size_t at) {
    char *value;
    if (!scalar(reader, text, &value)) return false;
    if (ids && !definition_id(value)) return definition_refuse(reader->definition, reader->field, "contains invalid ID %s", value);
    if (!*value) return wrong(reader, "contains an empty value");
    hydra_text_format(out, "%s%s", at ? "," : "", value);
    return true;
}
/* "[a, b]" as "a,b". A comma always separates, also inside quotes. */
static bool list(struct reader *reader, char *text, bool ids, char **value) {
    struct hydra_text out = {0}; size_t length, at = 0; bool good = true; char *next;
    text = trim(text); length = strlen(text);
    if (length < 2 || *text != '[' || text[length - 1] != ']') return wrong(reader, "must be an inline list");
    text[length - 1] = '\0'; text = trim(text + 1);
    if (!*text && !ids) return wrong(reader, "must not be empty");
    for (; good && *text; text = next) {
        size_t size = strcspn(text, ","); bool last = !text[size];
        next = text + size + !last; text[size] = '\0';
        good = list_item(reader, text, ids, &out, at++) && (last || *next || wrong(reader, "value is required"));
    }
    *value = definition_keep(reader->definition, hydra_text_take(&out));
    return good;
}
bool definition_names(const char *list_text, const char *id) {
    size_t length = strlen(id);
    for (; *list_text; list_text += strcspn(list_text, ","), list_text += *list_text == ',')
        if (strcspn(list_text, ",") == length && !strncmp(list_text, id, length)) return true;
    return false;
}

/* --- fields --- */

/* The first time that a field is given; again is refused. */
static bool first(struct reader *reader, bool *seen) {
    if (*seen) return wrong(reader, "duplicate field");
    return *seen = true;
}
static size_t name_at(const char *const names[], size_t count, const char *name) {
    size_t at = 0;
    while (at < count && strcmp(names[at], name)) at++;
    return at;
}
/* A relative path that stays below where it starts. */
bool definition_path(const char *path) {
    const char *at = path;
    if (!*path) return true;
    for (;;) {
        size_t length = strcspn(at, "/");
        if (!length || (length <= 2 && strspn(at, ".") >= length)) return false;
        if (!at[length]) return true;
        at += length + 1;
    }
}
static bool set_top(struct reader *reader, const char *key, char *value) {
    struct definition *definition = reader->definition; bool has_id = *definition->id != '\0'; long version;
    if (!strcmp(key, "version")) return first(reader, &reader->has_version) && number(reader, value, 1, 1, &version);
    if (!strcmp(key, "id")) return first(reader, &has_id) && kept_scalar(reader, value, &definition->id) && (definition_id(definition->id) || wrong(reader, "invalid workflow ID"));
    if (!strcmp(key, "description")) return first(reader, &reader->has_description) && kept_scalar(reader, value, &definition->description);
    if (!strcmp(key, "data")) return first(reader, &reader->has_data) && kept_scalar(reader, value, &definition->data) && (definition_path(definition->data) || wrong(reader, "must be a safe relative manifest path"));
    if (!strcmp(key, "parallelism")) return first(reader, &reader->has_parallelism) && number(reader, value, 1, 16, &definition->parallelism);
    return wrong(reader, "unknown top-level key");
}
static bool set_resource(struct reader *reader, const char *key, char *value) {
    if (!strcmp(key, "disk_mb")) return first(reader, &reader->has_resource[0]) && number(reader, value, 1, 1048576, &reader->definition->disk_mb);
    if (!strcmp(key, "max_heads")) return first(reader, &reader->has_resource[1]) && number(reader, value, 1, 64, &reader->definition->max_heads);
    return wrong(reader, "unknown resource key");
}
static bool retry_classes(struct reader *reader, char *value, char **classes) {
    static const char *const known[] = {"failure", "timeout", "interrupted", "configuration", NULL}; char word[65]; const char *at;
    if (!list(reader, value, true, classes)) return false;
    for (at = *classes; *at; at += strcspn(at, ","), at += *at == ',') {
        size_t length = strcspn(at, ",");
        memcpy(word, at, length); word[length] = '\0'; /* an ID, so at most 64 bytes */
        if (!f_listed(known, word)) return definition_refuse(reader->definition, reader->field, "unknown failure class %s", word);
    }
    return true;
}
static bool set_step(struct reader *reader, struct definition_step *step, const char *key, char *value) {
    size_t at = name_at(step_fields, FIELD_COUNT, key);
    if (at == FIELD_COUNT) return wrong(reader, "unknown step key");
    if (!first(reader, &step->has[at])) return false;
    switch (at) {
        case FIELD_ID: return kept_scalar(reader, value, &step->id) && (definition_id(step->id) || wrong(reader, "invalid step ID"));
        case FIELD_KIND: return kept_scalar(reader, value, &step->kind);
        case FIELD_NEEDS: return list(reader, value, true, &step->needs);
        case FIELD_RETRY: return number(reader, value, 0, 10, &step->retry);
        case FIELD_RETRY_BACKOFF: return number(reader, value, 0, 86400, &step->backoff);
        case FIELD_RETRY_ON: return retry_classes(reader, value, &step->retry_on);
        default: return boolean(reader, value, &step->idempotent);
    }
}
static bool set_timeout(struct reader *reader, const char *value, char **out) {
    long seconds; struct hydra_text text = {0};
    if (!number(reader, value, 1, 86400, &seconds)) return false;
    hydra_text_format(&text, "%ld", seconds);
    *out = definition_keep(reader->definition, hydra_text_take(&text));
    return true;
}
static bool set_arg(struct reader *reader, struct definition_step *step, const char *key, char *value) {
    size_t at = name_at(definition_args, ARG_COUNT, key); char **out;
    if (at == ARG_COUNT) return wrong(reader, "unknown argument key");
    if (!first(reader, &step->has_arg[at])) return false;
    out = &step->args[at];
    if (at == ARG_ARGV || at == ARG_REQUIRES) return list(reader, value, at == ARG_REQUIRES, out);
    if (at == ARG_TIMEOUT) return set_timeout(reader, value, out);
    if (at == ARG_FORCE || at == ARG_ALLOW_SHELL) return boolean(reader, value, out);
    if (at == ARG_COMMAND && value[strspn(value, " ")] == '[') return wrong(reader, "use argv for a command list");
    return kept_scalar(reader, value, out);
}

/* --- lines --- */

enum { SECTION_TOP, SECTION_STEPS, SECTION_RESOURCES };

static struct definition_step *new_step(struct definition *definition) {
    struct definition_step *step; char *none = definition_keep(definition, calloc(1, 1));
    if (wdr_grow((void **)&definition->steps, &definition->room, definition->count, sizeof(*definition->steps))) { (void)definition_refuse(definition, "file", "out of memory"); return NULL; }
    step = &definition->steps[definition->count++];
    *step = (struct definition_step){.id = none, .kind = none, .needs = none, .retry_on = none, .idempotent = none};
    for (size_t i = 0; i < ARG_COUNT; i++) step->args[i] = none;
    return step;
}
/* Splits "key: value" in place; NULL when text does not start with a key. */
static char *split_key(char *text) {
    size_t length = strspn(text, LOWER "_");
    if (!length || text[length] != ':') return NULL;
    text[length] = '\0';
    return text + length + 1 + strspn(text + length + 1, " ");
}
typedef bool (*step_setter)(struct reader *reader, struct definition_step *step, const char *key, char *value);
static bool step_line(struct reader *reader, const char *part, const char *key, char *value, step_setter set) {
    struct definition *definition = reader->definition; struct hydra_text text = {0}; char *field; bool good;
    hydra_text_format(&text, "steps[%zu]%s.%s", definition->count, part, key);
    if (!(field = hydra_text_take(&text))) return definition_refuse(definition, "file", "out of memory");
    reader->field = field;
    good = set(reader, &definition->steps[definition->count - 1], key, value);
    reader->field = "";
    free(field);
    return good;
}
static bool resource_line(struct reader *reader, const char *key, char *value) {
    struct hydra_text text = {0}; char *field; bool good;
    hydra_text_format(&text, "resources.%s", key);
    if (!(field = hydra_text_take(&text))) return definition_refuse(reader->definition, "file", "out of memory");
    reader->field = field;
    good = set_resource(reader, key, value);
    reader->field = "";
    free(field);
    return good;
}
static bool line_wrong(struct reader *reader, const char *message) {
    char field[40];
    return !f_format(field, sizeof(field), "line %zu", reader->line) && definition_refuse(reader->definition, field, "%s", message);
}
static bool top_line(struct reader *reader, char *text) {
    char *value;
    reader->section = !strcmp(text, "steps:") ? SECTION_STEPS : !strcmp(text, "resources:") ? SECTION_RESOURCES : SECTION_TOP;
    if (reader->section != SECTION_TOP) return true;
    if (!(value = split_key(text))) return line_wrong(reader, "expected top-level key");
    reader->field = text;
    return set_top(reader, text, value);
}
#define NO_YAML "unsupported indentation or YAML syntax"
static bool steps_line(struct reader *reader, char *text, size_t indent) {
    char *value;
    if (indent == 2 && !strncmp(text, "- ", 2)) {
        text += 1 + strspn(text + 1, " ");
        return (value = split_key(text)) ? new_step(reader->definition) && step_line(reader, "", text, value, set_step) : line_wrong(reader, NO_YAML);
    }
    if (!reader->definition->count || (indent != 4 && (indent != 6 || !reader->in_args))) return line_wrong(reader, NO_YAML);
    if (indent == 4 && !strcmp(text, "args:")) return reader->in_args = true;
    if (!(value = split_key(text))) return line_wrong(reader, NO_YAML);
    if (indent == 6) return step_line(reader, ".args", text, value, set_arg);
    reader->in_args = false;
    return step_line(reader, "", text, value, set_step);
}
/* Anchors, aliases, tags, merges, maps and blocks. */
static bool unsupported_line(const char *text) {
    if (strpbrk(text, "{}") || one_of(*text, ">|")) return true;
    for (const char *at = text; *at; at++)
        if ((at == text || one_of(at[-1], " :")) && (!strncmp(at, "<<:", 3) || (one_of(*at, "&*!") && one_of(at[1], LETTERS "_")))) return true;
    return false;
}
/* A comment starts at a "#" after a space, or that starts the line. */
static void drop_comment(char *line) {
    for (char *at = strchr(line, ' '); at; at = strchr(at, ' ')) {
        char *end = at + strspn(at, " ");
        if (*end == '#') { *at = '\0'; return; }
        at = end;
    }
}
static bool read_line(struct reader *reader, char *line) {
    size_t indent, length = strlen(line); char *value;
    if (length && line[length - 1] == '\r') line[length - 1] = '\0';
    if (strchr(line, '\t')) return line_wrong(reader, "tabs are unsupported");
    drop_comment(line);
    indent = strspn(line, " "); line += indent;
    if (!*line || *line == '#') return true;
    if (unsupported_line(line)) return line_wrong(reader, "unsupported YAML construct");
    if (!indent) return top_line(reader, line);
    if (reader->section == SECTION_STEPS) return steps_line(reader, line, indent);
    if (reader->section == SECTION_RESOURCES && indent == 2 && (value = split_key(line))) return resource_line(reader, line, value);
    return line_wrong(reader, NO_YAML);
}
static bool read_lines(struct reader *reader, char *text) {
    while (*text) {
        char *end = text + strcspn(text, "\n"), *next = end + (*end == '\n');
        *end = '\0'; reader->line++;
        if (!read_line(reader, text)) return false;
        text = next;
    }
    if (!reader->has_version) return definition_refuse(reader->definition, "version", "required");
    if (!*reader->definition->id) return definition_refuse(reader->definition, "id", "required");
    return reader->definition->count || definition_refuse(reader->definition, "steps", "at least one step is required");
}
bool definition_load(struct definition *definition, const char *file) {
    struct reader reader = {.definition = definition, .field = ""}; char *text = f_read(file, F_LIMIT);
    *definition = (struct definition){.file = file, .parallelism = 1, .disk_mb = 10240, .max_heads = 16};
    definition->id = definition->description = definition->data = definition_keep(definition, calloc(1, 1));
    if (!text) return definition_refuse(definition, "file", "cannot be read, or is larger than %u bytes", (unsigned)F_LIMIT);
    (void)(read_lines(&reader, text) && definition_check(definition));
    free(text);
    return !definition->error;
}
void definition_free(struct definition *definition) {
    for (size_t i = 0; i < definition->text_count; i++) free(definition->texts[i]);
    free(definition->texts); free(definition->steps); free(definition->by_id); free(definition->order); free(definition->error);
    *definition = (struct definition){0};
}
