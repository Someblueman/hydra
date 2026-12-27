#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "hydra_usage.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- JSON, as far as it is needed ------------------------------------------ */

static const char *space(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

/* Past a string that starts at p; NULL when it does not end. */
static const char *past_string(const char *p) {
    for (p++; *p && *p != '"'; p++) if (*p == '\\' && !*++p) return NULL;
    return *p ? p + 1 : NULL;
}

/* Past the value that starts at p; NULL when it is cut off. */
static const char *past_value(const char *p) {
    int depth = 0;
    if (*p == '"') return past_string(p);
    if (*p != '{' && *p != '[') { p += strcspn(p, ",}]"); return *p ? p : NULL; }
    while (p && *p) {
        if (*p == '"') { p = past_string(p); continue; }
        if (*p == '{' || *p == '[') depth++;
        else if ((*p == '}' || *p == ']') && !--depth) return p + 1;
        p++;
    }
    return NULL;
}

/* The value of a member of the object at p, or NULL. */
static const char *member(const char *p, const char *name) {
    size_t length = strlen(name);
    if (!p || *p != '{') return NULL;
    p = space(p + 1);
    while (p && *p == '"') {
        const char *key = p + 1, *end = past_string(p);
        bool found = end && (size_t)(end - key) == length + 1 && !strncmp(key, name, length);
        if (!end) return NULL;
        p = space(end);
        if (*p != ':') return NULL;
        p = space(p + 1);
        if (found) return p;
        p = past_value(p);
        if (!p) return NULL;
        p = space(p);
        if (*p == ',') p = space(p + 1);
    }
    return NULL;
}

/* A number that is not negative, rounded; false for null and anything else. */
static bool number(const char *p, uint64_t *value) {
    double parsed;
    if (!p || !isdigit((unsigned char)*p)) return false;
    parsed = strtod(p, NULL);
    if (!(parsed >= 0) || parsed > 9e15) return false;
    *value = (uint64_t)(parsed + 0.5);
    return true;
}

static uint64_t count_of(const char *object, const char *name) {
    uint64_t value;
    return number(member(object, name), &value) ? value : 0;
}

/* Whether the string at p is text (which needs no escapes). */
static bool is(const char *p, const char *text) {
    size_t length = strlen(text);
    return p && *p == '"' && !strncmp(p + 1, text, length) && p[length + 1] == '"';
}

/* "2026-12-17T07:50:42.053Z" as seconds since the epoch; 0 when malformed. */
static uint64_t time_of(const char *p) {
    int y, m, d, h, min, s;
    long long days;
    if (!p || sscanf(p, "\"%4d-%2d-%2dT%2d:%2d:%2d", &y, &m, &d, &h, &min, &s) != 6) return 0;
    if (y < 1970 || m < 1 || m > 12 || d < 1 || d > 31 || h < 0 || h > 23 || min < 0 || min > 59 || s < 0 || s > 60) return 0;
    if (m <= 2) { y--; m += 12; }
    days = 365LL * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + d - 719469;
    return (uint64_t)(days * 86400 + h * 3600 + min * 60 + s);
}

/* ---- what is added up --------------------------------------------------------- */

struct counts { uint64_t in, cached, out; };
struct hour { uint64_t at; struct counts used; };
struct limit { uint64_t observed, minutes, percent, resets; };
#define LIMITS 4
struct tally {
    uint64_t since;
    struct hour *hours;
    size_t count, room;
    struct limit limits[LIMITS];
    bool failed;
};

static void add(struct tally *t, uint64_t at, struct counts used) {
    uint64_t start = at - at % 3600;
    size_t i = t->count;
    if (at < t->since || (!used.in && !used.out)) return;
    /* Lines come almost in order, so the hour is the last one or near it. */
    while (i && t->hours[i - 1].at != start) i--;
    if (!i) {
        if (t->count == t->room) {
            size_t room = t->room ? t->room * 2 : 64;
            struct hour *more = realloc(t->hours, room * sizeof(*more));
            if (!more) { t->failed = true; return; }
            t->hours = more; t->room = room;
        }
        t->hours[t->count] = (struct hour){start, {0, 0, 0}};
        i = ++t->count;
    }
    t->hours[i - 1].used.in += used.in; t->hours[i - 1].used.cached += used.cached; t->hours[i - 1].used.out += used.out;
}

/* Keeps the newest state of each window; whether this is the state of one. */
static bool limit_seen(struct tally *t, uint64_t at, uint64_t minutes, const char *percent, const char *resets) {
    struct limit l = {at, minutes, 0, 0};
    size_t i;
    if (!at || !minutes || !number(percent, &l.percent) || !number(resets, &l.resets)) return false;
    if (l.percent > 100) l.percent = 100;
    for (i = 0; i < LIMITS && t->limits[i].minutes && t->limits[i].minutes != minutes; i++) { }
    if (i < LIMITS && t->limits[i].observed <= at) t->limits[i] = l;
    return true;
}

/* Agents that sit idle report again what they knew when their last answer came.
 * Within a window use only grows, so of two reports the one whose window ends
 * later counts, and of one window the higher. An end may be off by seconds. */
static void limit_merge(struct tally *t, struct limit l) {
    struct limit *kept;
    size_t i;
    if (!l.observed || !l.minutes) return;
    for (i = 0; i < LIMITS && t->limits[i].minutes && t->limits[i].minutes != l.minutes; i++) { }
    if (i == LIMITS) return;
    kept = &t->limits[i];
    if (!kept->minutes || l.resets > kept->resets + 60) *kept = l;
    else if (l.resets + 60 >= kept->resets &&
             (l.percent > kept->percent || (l.percent == kept->percent && l.observed > kept->observed))) *kept = l;
}

static int by_hour(const void *a, const void *b) {
    uint64_t left = ((const struct hour *)a)->at, right = ((const struct hour *)b)->at;
    return left < right ? -1 : left > right;
}

static int report(struct tally *t, FILE *out) {
    size_t i;
    if (t->count) qsort(t->hours, t->count, sizeof(*t->hours), by_hour);
    for (i = 0; i < t->count; i++)
        fprintf(out, "D\t%llu\t%llu\t%llu\t%llu\n", (unsigned long long)t->hours[i].at, (unsigned long long)t->hours[i].used.in,
                (unsigned long long)t->hours[i].used.cached, (unsigned long long)t->hours[i].used.out);
    for (i = 0; i < LIMITS; i++) if (t->limits[i].minutes)
        fprintf(out, "L\t%llu\t%llu\t%llu\t%llu\n", (unsigned long long)t->limits[i].observed, (unsigned long long)t->limits[i].minutes,
                (unsigned long long)t->limits[i].percent, (unsigned long long)t->limits[i].resets);
    free(t->hours);
    return t->failed || ferror(out) ? 1 : 0;
}

/* ---- Claude Code ---------------------------------------------------------------- */

/* The answer being read: its lines are added up once, when the next begins. */
struct answer { char id[96]; uint64_t at; struct counts used; };

static void answer_end(struct tally *t, struct answer *a) {
    if (a->id[0]) add(t, a->at, a->used);
    a->id[0] = '\0';
}

static void claude_line(struct tally *t, struct answer *a, const char *line) {
    const char *message, *usage, *id;
    size_t length;
    if (!strstr(line, "\"usage\"") || !is(member(line, "type"), "assistant")) return;
    message = member(line, "message");
    usage = member(message, "usage");
    id = member(message, "id");
    if (!usage || !id || *id != '"') return;
    length = strcspn(id + 1, "\"");
    if (!length || length >= sizeof(a->id)) return;
    if (strncmp(a->id, id + 1, length) != 0 || a->id[length]) answer_end(t, a);
    memcpy(a->id, id + 1, length); a->id[length] = '\0';
    a->at = time_of(member(line, "timestamp"));
    a->used.cached = count_of(usage, "cache_read_input_tokens");
    a->used.in = count_of(usage, "input_tokens") + count_of(usage, "cache_creation_input_tokens") + a->used.cached;
    a->used.out = count_of(usage, "output_tokens");
}

int hydra_usage_status(FILE *in, unsigned long long now, FILE *out) {
    static const struct { const char *name; uint64_t minutes; } windows[] = {{"five_hour", 300}, {"seven_day", 10080}};
    struct tally t;
    char *text = NULL;
    size_t room = 0, i;
    const char *limits;
    memset(&t, 0, sizeof(t));
    if (getdelim(&text, &room, '\0', in) < 0) { free(text); return 1; }
    limits = member(space(text), "rate_limits");
    for (i = 0; i < sizeof(windows) / sizeof(windows[0]); i++) {
        const char *window = member(limits, windows[i].name);
        (void)limit_seen(&t, now, windows[i].minutes, member(window, "used_percentage"), member(window, "resets_at"));
    }
    free(text);
    return report(&t, out);
}

int hydra_usage_merge(FILE *in, FILE *out) {
    struct tally t;
    unsigned long long observed, minutes, percent, resets;
    char line[256];
    memset(&t, 0, sizeof(t));
    while (fgets(line, sizeof(line), in))
        if (sscanf(line, "L\t%20llu\t%20llu\t%20llu\t%20llu", &observed, &minutes, &percent, &resets) == 4 && percent <= 100)
            limit_merge(&t, (struct limit){observed, minutes, percent, resets});
    if (ferror(in)) return 1;
    return report(&t, out);
}

/* ---- Codex ----------------------------------------------------------------------- */

/* limits: a line read so far told the state of a window. */
struct rollout { bool known, here, limits; struct counts total; };

/* The first line names the directory the session runs in. */
static bool rollout_here(const char *line, const char *cwd) {
    const char *payload = member(line, "payload");
    return is(member(payload, "cwd"), cwd);
}

static uint64_t since_last(uint64_t now, uint64_t before) { return now >= before ? now - before : now; }

static void codex_line(struct tally *t, struct rollout *r, const char *line) {
    const char *payload, *total, *limits, *window;
    static const char *const names[] = {"primary", "secondary"};
    struct counts now, used;
    uint64_t at;
    size_t i;
    if (!strstr(line, "\"token_count\"")) return;
    payload = member(line, "payload");
    if (!is(member(payload, "type"), "token_count")) return;
    at = time_of(member(line, "timestamp"));
    limits = member(payload, "rate_limits");
    for (i = 0; i < 2; i++) {
        window = member(limits, names[i]);
        if (limit_seen(t, at, count_of(window, "window_minutes"), member(window, "used_percent"), member(window, "resets_at"))) r->limits = true;
    }
    total = member(member(payload, "info"), "total_token_usage");
    if (!total || !r->here) return;
    now.in = count_of(total, "input_tokens"); now.cached = count_of(total, "cached_input_tokens"); now.out = count_of(total, "output_tokens");
    used.in = since_last(now.in, r->total.in); used.cached = since_last(now.cached, r->total.cached); used.out = since_last(now.out, r->total.out);
    r->total = now;
    add(t, at, used);
}

/* ---- files ------------------------------------------------------------------------ */

#define ROLLOUT_END 262144L
/* A session of another directory only tells the limits of the account, and
 * the newest of them are at its end: reads the last part of the file, and a
 * larger one while that has none. False, and back after the first line, when
 * all of the file has to be read. */
static bool limits_at_end(struct tally *t, struct rollout *r, FILE *in, char **line, size_t *room) {
    long after = ftell(in), size = after < 0 || fseek(in, 0, SEEK_END) ? -1 : ftell(in), part;
    for (part = ROLLOUT_END; part < size - after; part *= 8) {
        /* The part begins in the middle of a line. */
        if (fseek(in, size - part, SEEK_SET) || getline(line, room, in) < 0) break;
        while (getline(line, room, in) >= 0) codex_line(t, r, space(*line));
        if (r->limits) return true;
    }
    (void)fseek(in, after, SEEK_SET);
    return false;
}

static bool read_file(struct tally *t, bool codex, const char *path, const char *cwd) {
    struct answer answer;
    struct rollout rollout;
    char *line = NULL;
    size_t room = 0;
    FILE *in = fopen(path, "r");
    bool ok, first;
    if (!in) return false;
    memset(&answer, 0, sizeof(answer)); memset(&rollout, 0, sizeof(rollout));
    while (getline(&line, &room, in) >= 0) {
        const char *text = space(line);
        if (!codex) { claude_line(t, &answer, text); continue; }
        first = !rollout.known;
        if (first) { rollout.known = true; rollout.here = rollout_here(text, cwd); }
        codex_line(t, &rollout, text);
        if (first && !rollout.here && limits_at_end(t, &rollout, in, &line, &room)) break;
    }
    answer_end(t, &answer);
    ok = !ferror(in);
    fclose(in); free(line);
    return ok;
}

int hydra_usage_agent(const char *agent, unsigned long long since, const char *cwd, char *const *files, int count,
                      FILE *out, FILE *err) {
    struct tally t;
    bool codex = !strcmp(agent, "codex"), ok = true;
    int i, status;
    memset(&t, 0, sizeof(t));
    t.since = since;
    if (!codex && strcmp(agent, "claude") != 0) { fprintf(err, "unknown agent: %s\n", agent); return 1; }
    for (i = 0; i < count; i++) if (!read_file(&t, codex, files[i], cwd)) { fprintf(err, "cannot read %s\n", files[i]); ok = false; }
    status = report(&t, out);
    return ok ? status : 1;
}

/* ---- the status line people set ---------------------------------------------------- */

/* A code unit after \u; 0 when it is none. */
static unsigned unit(const char *p) {
    unsigned value;
    return strspn(p, "0123456789abcdefABCDEF") >= 4 && sscanf(p, "%4x", &value) == 1 ? value : 0;
}

static void put_utf8(unsigned c, FILE *out) {
    if (c < 0x80) { fputc((int)c, out); return; }
    if (c < 0x800) fputc((int)(0xC0 | c >> 6), out);
    else {
        if (c < 0x10000) fputc((int)(0xE0 | c >> 12), out);
        else { fputc((int)(0xF0 | c >> 18), out); fputc((int)(0x80 | (c >> 12 & 0x3F)), out); }
        fputc((int)(0x80 | (c >> 6 & 0x3F)), out);
    }
    fputc((int)(0x80 | (c & 0x3F)), out);
}

/* The escape at p, after its backslash; returns its last character. */
static const char *put_escape(const char *p, FILE *out) {
    static const char names[] = "nrtbf", values[] = "\n\r\t\b\f";
    const char *simple = strchr(names, *p);
    unsigned c;
    if (*p != 'u') { fputc(simple ? values[simple - names] : *p, out); return p; }
    c = unit(p + 1);
    if (!c) return p;
    p += 4;
    if (c >= 0xD800 && c < 0xDC00 && p[1] == '\\' && p[2] == 'u' && unit(p + 3) >= 0xDC00) {
        c = 0x10000 + ((c - 0xD800) << 10) + (unit(p + 3) - 0xDC00); p += 6;
    }
    put_utf8(c, out);
    return p;
}

static void put_string(const char *p, FILE *out) {
    for (p++; *p && *p != '"'; p++) {
        if (*p == '\\' && p[1]) p = put_escape(p + 1, out);
        else fputc(*p, out);
    }
}

static void put_options(const char *line, FILE *out) {
    static const char *const names[] = {"padding", "refreshInterval", "hideVimModeIndicator"};
    size_t i;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        const char *value = member(line, names[i]);
        if (value && strchr("0123456789tf", *value)) fprintf(out, ",\"%s\":%.*s", names[i], (int)strcspn(value, ",} \t\r\n"), value);
    }
}

int hydra_usage_status_line(bool options, char *const *files, int count, FILE *out) {
    int i;
    for (i = 0; i < count; i++) {
        FILE *in = fopen(files[i], "r");
        char *text = NULL;
        size_t room = 0;
        const char *line = NULL, *command;
        if (!in) continue;
        if (getdelim(&text, &room, '\0', in) >= 0) line = member(space(text), "statusLine");
        command = member(line, "command");
        if (command && *command == '"') {
            if (options) put_options(line, out); else put_string(command, out);
        }
        fclose(in); free(text);
        if (command) break;
    }
    return ferror(out) ? 1 : 0;
}
