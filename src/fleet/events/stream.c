#include "fleet/events/events.h"
#include "fleet/state/heads.h"
#include "fleet/state/locks.h"
#include "fleet/support/files.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool event_stream_of(struct event_stream *stream, const char *project, const char *head) {
    return f_valid_id(project, "project_") && f_valid_id(head, "head_") && !f_copy(stream->project, sizeof(stream->project), project) &&
        !f_copy(stream->head, sizeof(stream->head), head) &&
        !f_format(stream->directory, sizeof(stream->directory), "%s/projects/%s/heads/%s", f_state_root(), project, head) &&
        !f_format(stream->file, sizeof(stream->file), "%s/events/events.jsonl", stream->directory) &&
        !f_format(stream->lock, sizeof(stream->lock), "events_%s_%s", project, head);
}
bool event_lock(const struct event_stream *stream, const char *operation) {
    if (f_lock(stream->lock, operation)) return true;
    fputs("Error: the head's events are in use by another command\n", stderr);
    return false;
}
void event_unlock(const struct event_stream *stream) { f_unlock(stream->lock); }

int64_t event_number(const char *text, int64_t most) {
    size_t digits = strspn(text, "0123456789"); int64_t value;
    if (!digits || text[digits] || digits > 10 || (digits > 1 && *text == '0')) return -1;
    value = strtoll(text, NULL, 10);
    return value <= most ? value : -1;
}

/* Finds what in the first length bytes of a line. */
static const char *find(const char *line, size_t length, const char *what) {
    size_t size = strlen(what);
    for (const char *at = line, *end = line + length; (size_t)(end - at) >= size; at++) {
        if (!(at = memchr(at, *what, (size_t)(end - at) - size + 1))) return NULL;
        if (!memcmp(at, what, size)) return at;
    }
    return NULL;
}
/* The number after the first "sequence": that has one. */
static int64_t number_in(const char *line, size_t length) {
    static const char name[] = "\"sequence\":";
    const char *end = line + length, *at = line;
    while ((at = find(at, (size_t)(end - at), name))) {
        char digits[12]; size_t count = 0;
        for (at += sizeof(name) - 1; at < end && *at >= '0' && *at <= '9'; at++, count++) if (count < sizeof(digits)) digits[count] = *at;
        if (!count || at == end || (*at != ',' && *at != '}')) continue;
        if (count >= sizeof(digits)) return 0;
        digits[count] = '\0';
        return event_number(digits, EVENT_SEQUENCE_MAX);
    }
    return 0;
}
int64_t event_sequence(const char *line, size_t length) {
    static const char *const parts[] = {"\"schema_version\":1", "\"event_id\":\"evt_", "\"project_id\":\"project_", "\"head_id\":\"head_", "\"instance_id\":\"instance_"};
    int64_t sequence;
    if (length < 2 || length > EVENT_LINE_MAX || line[0] != '{' || line[length - 1] != '}' || memchr(line, '\0', length)) return 0;
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) if (!find(line, length, parts[i])) return 0;
    sequence = number_in(line, length);
    return sequence > 0 ? sequence : 0;
}

/* A whole file, however long: a log grows until it is trimmed. */
static bool read_all(struct event_log *log, const char *file) {
    int fd = open(file, O_RDONLY | O_CLOEXEC); struct stat st; bool done = false;
    if (fd < 0) return false;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && (log->bytes = malloc((size_t)st.st_size + 1))) {
        ssize_t got;
        while (log->size < (size_t)st.st_size && ((got = read(fd, log->bytes + log->size, (size_t)st.st_size - log->size)) > 0 || (got < 0 && errno == EINTR)))
            if (got > 0) log->size += (size_t)got;
        done = log->size == (size_t)st.st_size;
    }
    close(fd);
    return done;
}
static bool make_room(struct event_log *log, size_t *room) {
    size_t more = *room ? *room * 2 : 64; struct event_line *lines;
    if (log->count < *room) return true;
    if (!(lines = realloc(log->lines, more * sizeof(*lines)))) return false;
    log->lines = lines; *room = more;
    return true;
}
/* Adds a line, or says what is wrong with it. */
static const char *add_line(struct event_log *log, size_t *room, const char *text, size_t length) {
    int64_t sequence = event_sequence(text, length);
    if (!sequence) return "malformed record";
    if (log->count && sequence != log->lines[log->count - 1].sequence + 1) return "unexpected sequence";
    if (!make_room(log, room)) return "no memory";
    log->lines[log->count++] = (struct event_line){text, length, sequence};
    return NULL;
}
bool event_log_read(struct event_log *log, const char *file, bool quiet) {
    size_t room = 0, at = 0; const char *wrong = NULL;
    *log = (struct event_log){0};
    if (!read_all(log, file)) {
        if (!quiet) fprintf(stderr, "events: cannot read %s\n", file);
        return false;
    }
    while (at < log->size && !wrong) {
        const char *line = log->bytes + at, *end = memchr(line, '\n', log->size - at);
        size_t length = end ? (size_t)(end - line) : log->size - at;
        wrong = add_line(log, &room, line, length);
        at += length + 1;
    }
    if (wrong && !quiet) fprintf(stderr, "events: %s at line %zu\n", wrong, log->count + 1);
    return !wrong;
}
void event_log_free(struct event_log *log) { free(log->bytes); free(log->lines); *log = (struct event_log){0}; }

bool event_log_matches(const struct event_log *log, const struct event_stream *stream) {
    char project[96], head[96];
    if (f_format(project, sizeof(project), "\"project_id\":\"%s\"", stream->project) || f_format(head, sizeof(head), "\"head_id\":\"%s\"", stream->head)) return false;
    for (size_t i = 0; i < log->count; i++)
        if (!find(log->lines[i].text, log->lines[i].length, project) || !find(log->lines[i].text, log->lines[i].length, head)) return false;
    return true;
}

static bool cursor_path(char path[F_PATH], const char *file) { return !f_format(path, F_PATH, "%s.next-sequence", file); }
bool event_cursor_save(const char *file, int64_t next) {
    char path[F_PATH], text[32];
    return next <= EVENT_SEQUENCE_MAX && cursor_path(path, file) && !f_format(text, sizeof(text), "%" PRId64 "\n", next) && !f_write(path, text, strlen(text), true);
}
bool event_log_keep_from(const struct event_log *log, const char *file, size_t first) {
    const char *from = first < log->count ? log->lines[first].text : log->bytes + log->size;
    return log->count && event_cursor_save(file, log->lines[log->count - 1].sequence + 1) && !f_write(file, from, (size_t)(log->bytes + log->size - from), true);
}

/* Whether the directory beside the log shows that events were archived. What
 * cannot be told counts as yes. */
static bool archived(const char *file) {
    char path[F_PATH], *slash; struct stat st; DIR *entries; struct dirent *entry; bool found = false;
    if (f_copy(path, sizeof(path), file) || !(slash = strrchr(path, '/')) || f_copy(slash, sizeof(path) - (size_t)(slash - path), "/archive")) return true;
    if (lstat(path, &st)) return errno != ENOENT;
    if (!S_ISDIR(st.st_mode) || !(entries = opendir(path))) return true;
    while (!found && (entry = readdir(entries))) found = strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..");
    closedir(entries);
    return found;
}
static int64_t cursor_read(const char *file) {
    char path[F_PATH], *text; struct stat st; int64_t next;
    if (!cursor_path(path, file)) return -1;
    if (lstat(path, &st)) return errno == ENOENT && !archived(file) ? 1 : -1;
    if (!S_ISREG(st.st_mode) || !(text = f_read(path, 64))) return -1;
    text[strcspn(text, "\n")] = '\0';
    next = event_number(text, EVENT_SEQUENCE_MAX);
    free(text);
    return next > 0 ? next : -1;
}
/* The last line of an open log of size bytes, as its number; 0 when it is not
 * a valid event. Only the end is read: this runs for every event. */
static int64_t last_sequence(int fd, off_t size) {
    static char end[EVENT_LINE_MAX + 3];
    size_t want = size < (off_t)sizeof(end) ? (size_t)size : sizeof(end), used = 0, start; ssize_t got;
    while (used < want && (got = pread(fd, end + used, want - used, size - (off_t)(want - used))) > 0) used += (size_t)got;
    if (used < want) return 0;
    if (end[used - 1] == '\n') used--;
    for (start = used; start && end[start - 1] != '\n'; start--) {}
    return event_sequence(end + start, used - start);
}
int64_t event_next_sequence(const char *file) {
    int fd = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW); struct stat st; int64_t next = -1;
    if (fd < 0) return errno == ENOENT ? cursor_read(file) : -1;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode)) {
        int64_t last = st.st_size ? last_sequence(fd, st.st_size) : 0;
        next = !st.st_size ? cursor_read(file) : last && last < EVENT_SEQUENCE_MAX ? last + 1 : -1;
    }
    close(fd);
    return next;
}
