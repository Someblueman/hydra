#include "fleet/waiting/waiting.h"
#include "fleet/support/sha256.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The JSON is read as a stream of strings and marks, because a tool's input and
 * output have no size limit. Strings stay escaped as they came: what an answer
 * hands back has to be the input itself. */

#define DEPTH 8U         /* of what is looked at; deeper values are passed over */
#define DIGEST_BYTES 4096U
/* A buffer that takes no more than CALL_LIMIT bytes and then says so. */
struct part { struct hydra_text text; bool full; };
static void part_add(struct part *part, const char *bytes, size_t length) {
    size_t room = CALL_LIMIT - part->text.length;
    if (length > room) { part->full = true; length = room; }
    if (length) hydra_text_format(&part->text, "%.*s", (int)length, bytes);
}
static void part_start(struct part *part) { if (part->text.bytes) part->text.bytes[0] = '\0'; part->text.length = 0; part->full = false; }
static const char *part_text(const struct part *part) { return part->text.bytes ? part->text.bytes : ""; }

/* What of a tool's input says best what it would do, in this order. */
enum { WANTED = 7 };
static const char *const wanted[WANTED] = {"command", "file_path", "notebook_path", "url", "query", "pattern", "description"};
/* The members of the outer object that count. */
enum top { TOP_EVENT, TOP_AGENT, TOP_TOOL, TOP_TYPE, TOP_MESSAGE, TOP_TRANSCRIPT, TOP_MODE, TOP_SAID, TOPS };
static const char *const tops[TOPS] = {"hook_event_name", "agent_id", "tool_name", "notification_type", "message", "transcript_path", "permission_mode", "last_assistant_message"};

struct reader {
    struct call *call;
    unsigned depth;
    struct level { char key[128]; bool object, valued; } at[DEPTH + 1];
    struct part string, raw;             /* the string being read, the tool's input */
    char *top[TOPS], *member[WANTED], *question;
    size_t start;                        /* of the member of the input, in raw */
    struct hydra_text members, questions, choices; /* to show, for the file, to show */
    /* The question being read, its options and one of these. */
    char *asked; struct hydra_text labels, listed; char *label, *about; unsigned options, asks; bool multiple;
    bool quoted, escaped, failed;
};
static bool keyed(const struct reader *r, unsigned depth, const char *name) { return !strcmp(r->at[depth].key, name); }
static bool in_input(const struct reader *r) { return keyed(r, 1, "tool_input"); }
static void set(struct reader *r, char **field, const char *value) {
    free(*field);
    if (!(*field = strdup(value))) r->failed = true;
}
static void set_first(struct reader *r, char **field, const char *value) { if (!*field) set(r, field, value); }
static void raw(struct reader *r, const char *bytes, size_t length) { if (in_input(r)) part_add(&r->raw, bytes, length); }
/* Adds text to show, its later lines set in. */
static void add_lines(struct hydra_text *out, const char *text) {
    for (size_t length; ; text += length + 1) {
        length = strcspn(text, "\n");
        if (length) hydra_text_format(out, "%.*s", (int)length, text);
        if (!text[length]) return;
        hydra_text_add(out, "\n  ");
    }
}
static void add_shown(struct reader *r, struct hydra_text *out, const char *escaped) {
    char *text = strdup(escaped);
    if (!text) { r->failed = true; return; }
    waiting_unescape(text); add_lines(out, text);
    free(text);
}

/* --- the parts of a tool's input --- */

/* One member of the input ended: "name: value". */
static void member_done(struct reader *r) {
    char *copy, *value; size_t length;
    if (!in_input(r) || !r->at[2].valued || r->raw.full) return;
    if (!(copy = value = strdup(part_text(&r->raw) + r->start))) { r->failed = true; return; }
    length = strlen(copy);
    if (*copy == '"' && length > 1) { copy[length - 1] = '\0'; value++; waiting_unescape(value); }
    hydra_text_format(&r->members, "%s:%s", r->at[2].key, strchr(value, '\n') ? "\n  " : " ");
    add_lines(&r->members, value);
    hydra_text_add(&r->members, "\n");
    free(copy);
}
static void option_done(struct reader *r) {
    hydra_text_format(&r->labels, "\t%s", r->label ? r->label : "");
    hydra_text_format(&r->listed, "  %u. ", ++r->options);
    if (r->label) add_shown(r, &r->listed, r->label);
    if (r->about && *r->about) { hydra_text_add(&r->listed, ": "); add_shown(r, &r->listed, r->about); }
    hydra_text_add(&r->listed, "\n");
}
static void question_done(struct reader *r) {
    char *labels = hydra_text_take(&r->labels), *listed = hydra_text_take(&r->listed); const char *asked = r->asked ? r->asked : "";
    if (!labels || !listed) r->failed = true;
    else {
        hydra_text_format(&r->questions, "%d\t%s%s\n", r->multiple, asked, labels);
        if (r->asks++) hydra_text_add(&r->choices, "\n");
        add_shown(r, &r->choices, asked);
        hydra_text_format(&r->choices, "%s\n%s", r->multiple ? " (choose any)" : "", listed);
    }
    free(labels); free(listed); free(r->asked);
    r->asked = NULL; r->multiple = false; r->options = 0;
}
static bool in_questions(const struct reader *r) { return in_input(r) && keyed(r, 2, "questions"); }
static bool in_option(const struct reader *r) { return in_questions(r) && r->depth == 6 && keyed(r, 4, "options"); }

/* --- strings and marks --- */

static void top_done(struct reader *r, const char *text) {
    for (size_t i = 0; i < TOPS; i++) if (keyed(r, 1, tops[i])) set(r, &r->top[i], text);
}
static void input_done(struct reader *r, const char *text) {
    const char *key = r->at[r->depth].key;
    for (size_t i = 0; i < WANTED; i++) if (!strcmp(key, wanted[i])) set_first(r, &r->member[i], text);
    if (!strcmp(key, "question")) set_first(r, &r->question, text);
    if (in_questions(r) && r->depth == 4 && !strcmp(key, "question")) set(r, &r->asked, text);
    if (in_option(r) && !strcmp(key, "label")) set(r, &r->label, text);
    if (in_option(r) && !strcmp(key, "description")) set(r, &r->about, text);
}
static void string_done(struct reader *r) {
    const char *text = part_text(&r->string); struct level *level = &r->at[r->depth <= DEPTH ? r->depth : 0];
    raw(r, "\"", 1); raw(r, text, r->string.text.length); raw(r, "\"", 1);
    if (r->string.full && in_input(r)) r->raw.full = true;
    if (r->depth > DEPTH || !r->depth) return;
    if (level->object && !level->valued) (void)hydra_text_show(level->key, sizeof(level->key), text);
    else if (r->depth == 1) top_done(r, text);
    else if (in_input(r)) input_done(r, text);
}
static void opened(struct reader *r, char mark) {
    if (mark == '{' && r->depth && keyed(r, 1, "background_tasks")) r->call->tasks++;
    raw(r, &mark, 1);
    if (++r->depth > DEPTH) return;
    r->at[r->depth] = (struct level){.object = mark == '{'};
    if (r->depth == 6) { free(r->label); free(r->about); r->label = r->about = NULL; }
}
static void closed(struct reader *r, char mark) {
    if (mark == '}' && r->depth == 2) member_done(r);
    else if (mark == '}' && r->depth == 4 && in_questions(r)) question_done(r);
    else if (mark == '}' && in_option(r)) option_done(r);
    if (r->depth && --r->depth) raw(r, &mark, 1);
}
static void comma(struct reader *r) {
    if (r->depth == 2) member_done(r);
    if (r->depth <= DEPTH) r->at[r->depth].valued = false;
    if (r->depth == 1) r->at[1].key[0] = '\0';
    raw(r, ",", 1);
}
static void colon(struct reader *r) {
    if (r->depth <= DEPTH) r->at[r->depth].valued = true;
    if (r->depth > 1) raw(r, ":", 1);
    if (r->depth == 2) r->start = r->raw.text.length;
}
/* A byte of a number, true, false or null. */
static void bare(struct reader *r, char c) {
    raw(r, &c, 1);
    if (c == 't' && r->depth == 4 && in_questions(r) && keyed(r, 4, "multiSelect")) r->multiple = true;
}
static void mark(struct reader *r, char c) {
    if (c == '{' || c == '[') opened(r, c);
    else if (c == '}' || c == ']') closed(r, c);
    else if (c == ',') comma(r);
    else if (c == ':') colon(r);
    else if (!strchr(" \t\r\n", c)) bare(r, c);
}
/* The part of a string up to its end or that of the bytes. */
static size_t string_part(struct reader *r, const char *bytes, size_t length) {
    size_t i = 0;
    for (; i < length && (r->escaped || bytes[i] != '"'); i++) r->escaped = !r->escaped && bytes[i] == '\\';
    part_add(&r->string, bytes, i);
    if (i == length) return i;
    r->quoted = false; string_done(r);
    return i + 1;
}
static void take_bytes(struct reader *r, char *bytes, size_t length) {
    for (size_t i = 0; i < length; i++) if (!bytes[i]) bytes[i] = ' ';
    for (size_t i = 0; i < length;) {
        if (r->quoted) { i += string_part(r, bytes + i, length - i); continue; }
        if (bytes[i] == '"') { r->quoted = true; part_start(&r->string); } else mark(r, bytes[i]);
        i++;
    }
}
static bool read_all(struct reader *r, int fd) {
    char bytes[16384]; ssize_t got;
    while ((got = read(fd, bytes, sizeof(bytes))) > 0 || (got < 0 && errno == EINTR)) if (got > 0) take_bytes(r, bytes, (size_t)got);
    return !got;
}

/* --- what it amounts to --- */

static const char *said(const struct reader *r, enum top which) { return r->top[which] ? r->top[which] : ""; }
static void token(char out[81], const char *text) {
    size_t length = 0;
    for (; *text && length < 80; text++, length++) out[length] = strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.:-", *text) ? *text : '_';
    out[length] = '\0';
}
/* For one line: an escape that stands for a character nobody sees is a space. */
static void line_unescape(char *text) {
    char *out = text;
    while (*text) {
        if (*text != '\\' || !text[1]) { *out++ = *text++; continue; }
        *out++ = strchr("\"\\/", text[1]) ? text[1] : ' ';
        text += text[1] == 'u' && strspn(text + 2, "0123456789abcdefABCDEF") >= 4 ? 6 : 2;
    }
    *out = '\0';
}
static bool detail(struct reader *r) {
    struct call *call = r->call; struct hydra_text text = {0}; char *whole; const char *value = NULL;
    if (!strcmp(call->tool, "AskUserQuestion")) value = r->question ? r->question : "";
    else if (!strcmp(call->tool, "ExitPlanMode")) value = "approve its plan";
    else if (!*call->tool) value = said(r, TOP_MESSAGE);
    if (value) hydra_text_add(&text, value);
    else {
        hydra_text_add(&text, call->tool);
        for (size_t i = 0; i < WANTED; i++) if (r->member[i] && *r->member[i]) { hydra_text_format(&text, ": %s", r->member[i]); break; }
    }
    if (!(whole = hydra_text_take(&text))) return false;
    line_unescape(whole); waiting_detail(call->detail, whole);
    free(whole);
    return true;
}
static char *shown(struct reader *r) {
    char *text; size_t length;
    if (!strcmp(r->call->event, "Stop")) { if ((text = strdup(said(r, TOP_SAID)))) waiting_unescape(text); }
    else text = hydra_text_take(strcmp(r->call->tool, "AskUserQuestion") ? &r->members : &r->choices);
    if (!text) return NULL;
    waiting_plain(text);
    for (length = strlen(text); length && text[length - 1] == '\n';) text[--length] = '\0';
    return text;
}
static bool finish(struct reader *r) {
    struct call *call = r->call; char digest[65]; size_t length = r->raw.text.length;
    token(call->event, said(r, TOP_EVENT)); token(call->agent, said(r, TOP_AGENT)); token(call->tool, said(r, TOP_TOOL)); token(call->type, said(r, TOP_TYPE));
    f_sha256_text(part_text(&r->raw), length < DIGEST_BYTES ? length : DIGEST_BYTES, digest);
    memcpy(call->digest, digest, 16); call->digest[16] = '\0';
    call->big = r->raw.full;
    call->mode = strdup(said(r, TOP_MODE)); call->transcript = strdup(said(r, TOP_TRANSCRIPT));
    if (call->transcript) waiting_unescape(call->transcript);
    call->text = shown(r); call->questions = hydra_text_take(&r->questions); call->input = hydra_text_take(&r->raw.text);
    return detail(r) && !r->failed && call->mode && call->transcript && call->text && call->questions && call->input;
}
static void reader_free(struct reader *r) {
    struct hydra_text *texts[] = {&r->string.text, &r->raw.text, &r->members, &r->questions, &r->choices, &r->labels, &r->listed};
    for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); i++) hydra_text_free(texts[i]);
    for (size_t i = 0; i < TOPS; i++) free(r->top[i]);
    for (size_t i = 0; i < WANTED; i++) free(r->member[i]);
    free(r->question); free(r->asked); free(r->label); free(r->about); free(r);
}
bool call_read(struct call *call, int fd) {
    struct reader *r = calloc(1, sizeof(*r)); bool done;
    *call = (struct call){0};
    if (!r) return false;
    r->call = call;
    done = read_all(r, fd) && finish(r);
    reader_free(r);
    return done;
}
void call_free(struct call *call) {
    free(call->mode); free(call->transcript); free(call->input); free(call->text); free(call->questions);
    *call = (struct call){0};
}
