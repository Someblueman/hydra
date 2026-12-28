#include "fleet/waiting/waiting.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <errno.h>
#include <string.h>
#include <unistd.h>

#define REPORT_BYTES 8192U
#define MESSAGE_BYTES 1024U  /* of a text in base64 */
#define IDS 64U

/* What was said last of each wait, so that a repeated report is one. A name that
 * was not used for the longest time makes room for a new one. */
struct heard { char id[81], state[8], kind[12], detail[MESSAGE_BYTES]; };
struct output {
    enum { TEXT, ESCAPE, REPORT } at;
    char report[REPORT_BYTES + 1]; size_t length;
    struct heard heard[IDS]; size_t next;
    bool titles, ended; status_take take; void *context;
};

static struct heard *heard_of(struct output *o, const char *id) {
    struct heard *heard;
    for (size_t i = 0; i < IDS; i++) if (!strcmp(o->heard[i].id, id)) return &o->heard[i];
    heard = &o->heard[o->next];
    o->next = (o->next + 1) % IDS;
    *heard = (struct heard){0};
    (void)hydra_text_show(heard->id, sizeof(heard->id), id);
    return heard;
}
static bool was(const struct heard *heard, const char *state) { return !strcmp(heard->state, state); }
static void tell(struct output *o, const char *state, const char *kind, const char *id, const char *detail) {
    struct heard *heard = heard_of(o, id), said = {{0}, {0}, {0}, {0}}; bool named = strcmp(id, "-") != 0;
    if (named && strcmp(state, "blocked")) state = "clear";
    /* The end of a turn is one report, however often it is repeated, and an agent
     * that starts without a task waits for nothing. */
    else if (!strcmp(state, "idle") && !was(heard, "working") && !was(heard, "blocked")) return;
    else if (!strcmp(state, "done") && (was(heard, "done") || was(heard, "idle"))) return;
    if (!hydra_text_copy(said.id, sizeof(said.id), id) || !hydra_text_copy(said.state, sizeof(said.state), state) ||
        !hydra_text_copy(said.kind, sizeof(said.kind), kind) || !hydra_text_copy(said.detail, sizeof(said.detail), detail)) return;
    if (!memcmp(heard, &said, sizeof(said))) return;
    *heard = said;
    if (!o->take(o->context, &(struct status_row){heard->state, heard->kind, heard->id, heard->detail})) o->ended = true;
}

/* --- OSC 7501 --- */

static void decode(char out[MESSAGE_BYTES], const char *text) {
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    unsigned held = 0, bits = 0; size_t length = 0, read = 0;
    for (; *text && read < MESSAGE_BYTES; text++) {
        const char *digit = strchr(digits, *text);
        if (!digit) continue;
        held = (held << 6 | (unsigned)(digit - digits)) & 0xFFFFU; bits += 6; read++;
        if (bits < 8) continue;
        bits -= 8;
        out[length] = (char)(held >> bits & 0xFFU);
        if ((unsigned char)out[length] < 32 || out[length] == 127) out[length] = ' ';
        length++;
    }
    out[length] = '\0';
}
static void safe_id(char out[81], const char *text) {
    size_t length = 0;
    for (; *text && length < 80; text++, length++) out[length] = strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_./-", *text) ? *text : '_';
    if (!length) out[length++] = '-';
    out[length] = '\0';
}
/* name=value:name=value */
enum part { STATE, KIND, ID, MESSAGE, PARTS };
static void split(char *text, const char *part[PARTS]) {
    static const char *const names[PARTS] = {"state", "kind", "id", "msg"};
    for (char *next; text; text = next) {
        char *value;
        if ((next = strchr(text, ':'))) *next++ = '\0';
        if (!(value = strchr(text, '='))) continue;
        *value++ = '\0';
        for (size_t i = 0; i < PARTS; i++) if (!strcmp(text, names[i])) part[i] = value;
    }
}
static void status(struct output *o, char *text) {
    static const char *const states[] = {"working", "done", "idle", "clear", NULL}; const char *part[PARTS] = {"", "", "", ""}; char id[81], detail[MESSAGE_BYTES];
    split(text, part);
    safe_id(id, part[ID]); decode(detail, part[MESSAGE]);
    if (!strcmp(part[STATE], "blocked")) {
        const char *shown = *detail ? detail : !strcmp(part[KIND], "auth") ? "Sign in" : "-";
        tell(o, "blocked", strcmp(part[KIND], "permission") ? "question" : "permission", id, shown);
    } else if (!strcmp(part[STATE], "error")) tell(o, "done", "-", id, "-");
    else if (f_listed(states, part[STATE])) tell(o, part[STATE], "-", id, "-");
}

/* --- Gemini CLI --- */

/* It writes one of these at every change of state, and Ready after a dismissed
 * question as well as at the end of a turn. */
static bool begins(const char *text, const char *with) { return !strncmp(text, with, strlen(with)); }
static void title(struct output *o, const char *text) {
    if (begins(text, "\342\234\213  Action Required")) tell(o, "blocked", "permission", "-", "-");
    else if (begins(text, "\342\234\246  Working")) tell(o, "working", "-", "-", "-");
    else if (begins(text, "\342\227\207  Ready")) tell(o, was(heard_of(o, "-"), "working") ? "done" : "idle", "-", "-", "-");
}

/* --- the bytes --- */

static void report_done(struct output *o) {
    o->report[o->length] = '\0';
    if (begins(o->report, "7501;")) status(o, o->report + 5);
    else if (o->titles && begins(o->report, "0;")) title(o, o->report + 2);
}
/* ESC ] text, ended by BEL, by ESC \ or by any other escape. */
static void take(struct output *o, char byte) {
    if (o->at == REPORT && (byte == '\033' || byte == '\007' || byte == '\r')) { o->at = TEXT; report_done(o); }
    if (byte == '\033') o->at = ESCAPE;
    else if (o->at == ESCAPE) { o->at = byte == ']' ? REPORT : TEXT; o->length = 0; }
    else if (o->at == REPORT && byte) {
        if (o->length == REPORT_BYTES) o->at = TEXT; else o->report[o->length++] = byte;
    }
}
void output_read(int fd, bool titles, status_take taker, void *context) {
    static struct output o; char bytes[4096]; ssize_t got;
    o = (struct output){.titles = titles, .take = taker, .context = context};
    while (!o.ended && ((got = read(fd, bytes, sizeof(bytes))) > 0 || (got < 0 && errno == EINTR && !f_stopped)))
        for (ssize_t i = 0; i < got && !o.ended; i++) take(&o, bytes[i]);
}
