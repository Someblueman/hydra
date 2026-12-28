#include "fleet/events/events.h"
#include "fleet/support/files.h"
#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Archived events: archive/events-<...>.jsonl with a .meta file beside it that
 * says what it holds and until when. An archive that does not match its meta
 * file is never removed and counts as if it filled the whole archive. */
#define META_LIMIT 2048U
#define SUMMARY "expiry-summary.jsonl"
#define SUMMARY_LINES 64U
#define YEAR 31536000LL
#define ARCHIVE_BYTES 67108864LL

enum { FIRST, LAST, CREATED, EXPIRES, BYTES, COUNT, NUMBERS };
static const char *const number_names[NUMBERS] = {"first_sequence", "last_sequence", "created_at", "expires_at", "bytes", "event_count"};
struct archive { char path[F_PATH]; int64_t numbers[NUMBERS]; char sha256[65]; };
struct archives { char directory[F_PATH]; struct dirent **entries; int count; };

static bool refuse(const char *why) { fprintf(stderr, "Error: %s\n", why); return false; }
static bool regular(const char *path) { struct stat st; return !lstat(path, &st) && S_ISREG(st.st_mode); }
static bool ends(const char *name, const char *with) {
    size_t length = strlen(name), size = strlen(with);
    return length > size && !strcmp(name + length - size, with);
}

/* One name=value line of a meta file; seen has a bit for each name. */
static bool meta_line(struct archive *archive, char *line, const char *stream, unsigned *seen) {
    char *value = strchr(line, '='); size_t name; const char *const texts[] = {"schema_version", "stream_id", "sha256"};
    if (!value || strchr(value + 1, '=')) return false;
    *value++ = '\0';
    for (name = 0; name < NUMBERS && strcmp(line, number_names[name]); name++) {}
    if (name == NUMBERS) while (name < NUMBERS + 3U && strcmp(line, texts[name - NUMBERS])) name++;
    if (name == NUMBERS + 3U || *seen & 1U << name) return false;
    *seen |= 1U << name;
    if (name < NUMBERS) return (archive->numbers[name] = event_number(value, EVENT_SEQUENCE_MAX)) >= 0;
    if (name == NUMBERS) return !strcmp(value, "1");
    if (name == NUMBERS + 1U) return !strcmp(value, stream);
    return strlen(value) == 64 && strspn(value, "0123456789abcdef") == 64 && !f_copy(archive->sha256, sizeof(archive->sha256), value);
}
static bool meta_read(struct archive *archive, const struct event_stream *stream) {
    char path[F_PATH], owner[160], *text, *line, *next; unsigned seen = 0; bool good = true;
    if (f_format(path, sizeof(path), "%s.meta", archive->path) || f_format(owner, sizeof(owner), "%s/%s", stream->project, stream->head) ||
        !regular(path) || !(text = f_read(path, META_LIMIT))) return false;
    for (line = text; good && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = '\0';
        good = meta_line(archive, line, owner, &seen);
    }
    free(text);
    return good && seen == (1U << (NUMBERS + 3U)) - 1U;
}
static bool numbers_fit(const int64_t *n) {
    return n[CREATED] > 0 && n[EXPIRES] > n[CREATED] && n[EXPIRES] - n[CREATED] <= YEAR && n[BYTES] <= ARCHIVE_BYTES && n[COUNT] > 0 && n[FIRST] > 0;
}
static bool holds(const struct event_log *log, const struct archive *archive, const struct event_stream *stream) {
    const int64_t *n = archive->numbers; char digest[65];
    if (!log->count || (int64_t)log->size != n[BYTES] || (int64_t)log->count != n[COUNT] || log->lines[0].sequence != n[FIRST] ||
        log->lines[log->count - 1].sequence != n[LAST] || !event_log_matches(log, stream)) return false;
    f_sha256_text(log->bytes, log->size, digest);
    return !strcmp(digest, archive->sha256);
}
/* Whether the archive is what its meta file says; its events are in log. */
static bool archive_read(struct archive *archive, struct event_log *log, const struct archives *all, const char *name, const struct event_stream *stream) {
    *log = (struct event_log){0};
    return !strncmp(name, "events-", 7) && f_name(name) && !f_path(archive->path, sizeof(archive->path), all->directory, name) && regular(archive->path) &&
        meta_read(archive, stream) && numbers_fit(archive->numbers) && event_log_read(log, archive->path, true) && holds(log, archive, stream);
}

static int archive_or_meta(const struct dirent *entry) { return (ends(entry->d_name, ".jsonl") && strcmp(entry->d_name, SUMMARY)) || ends(entry->d_name, ".meta"); }
static bool archives_list(struct archives *all, const struct event_stream *stream) {
    struct stat st;
    *all = (struct archives){.count = 0};
    if (f_format(all->directory, sizeof(all->directory), "%s/events/archive", stream->directory)) return false;
    if (lstat(all->directory, &st)) return errno == ENOENT;
    if (S_ISDIR(st.st_mode) && (all->count = scandir(all->directory, &all->entries, archive_or_meta, alphasort)) >= 0) return true;
    all->count = 0;
    return refuse("the event archive is not a directory that can be read");
}
static void archives_free(struct archives *all) {
    for (int i = 0; i < all->count; i++) free(all->entries[i]);
    free(all->entries);
}
static bool has_archive(const struct archives *all, const char *meta) {
    size_t length = strlen(meta) - strlen(".meta");
    for (int i = 0; i < all->count; i++) if (strlen(all->entries[i]->d_name) == length && !strncmp(all->entries[i]->d_name, meta, length)) return true;
    return false;
}

/* An archive that starts where the log starts is what an interrupted run left:
 * the log still holds its events. */
static bool finish_one(const struct event_stream *stream, struct event_log *log, const struct archive *archive, const struct event_log *kept, bool dry_run) {
    if (kept->size > log->size || memcmp(kept->bytes, log->bytes, kept->size))
        return refuse("an event archive differs from the events it was made of; compare the two before you retain again");
    if (dry_run) { printf("Archive: would-resume\t%s\t%" PRId64 "-%" PRId64 "\n", archive->path, archive->numbers[FIRST], archive->numbers[LAST]); return true; }
    if (!event_log_keep_from(log, stream->file, kept->count)) return refuse("the events could not be saved");
    printf("Archive: %s\n", archive->path);
    event_log_free(log);
    return event_log_read(log, stream->file, false);
}
static bool finish_interrupted(const struct event_stream *stream, struct event_log *log, const struct archives *all, bool dry_run, bool *found) {
    bool good = true;
    for (int i = 0; good && i < all->count && !(*found && dry_run); i++) {
        struct archive archive; struct event_log kept;
        if (archive_read(&archive, &kept, all, all->entries[i]->d_name, stream) && log->count && archive.numbers[FIRST] == log->lines[0].sequence) {
            *found = true;
            good = finish_one(stream, log, &archive, &kept, dry_run);
        }
        event_log_free(&kept);
    }
    return good;
}

/* Notes an expired archive in the summary, which keeps its last lines, and
 * removes it. */
static bool expire(const struct archives *all, const struct archive *archive) {
    char path[F_PATH], meta[F_PATH], *old = NULL, *text; const char *from; struct hydra_text all_lines = {0}; struct stat st; bool saved;
    if (f_path(path, sizeof(path), all->directory, SUMMARY) || f_format(meta, sizeof(meta), "%s.meta", archive->path)) return false;
    if (!lstat(path, &st) && (!S_ISREG(st.st_mode) || !(old = f_read(path, F_LIMIT)))) return refuse("the summary of expired archives cannot be read");
    hydra_text_add(&all_lines, old ? old : "");
    hydra_text_format(&all_lines, "{\"schema_version\":1,\"status\":\"expired\",\"archive\":\"%s\",\"first_sequence\":%" PRId64 ",\"last_sequence\":%" PRId64 ",\"sha256\":\"%s\",\"expired_at\":%lld}\n",
        strrchr(archive->path, '/') + 1, archive->numbers[FIRST], archive->numbers[LAST], archive->sha256, (long long)time(NULL));
    free(old);
    if (!(text = hydra_text_take(&all_lines))) return false;
    from = text + strlen(text);
    for (unsigned lines = 0; from > text && (from[-1] != '\n' || lines++ < SUMMARY_LINES); from--) {}
    saved = !f_write(path, from, strlen(from), true);
    free(text);
    return (saved && !unlink(archive->path) && !unlink(meta)) || refuse("an expired event archive could not be removed");
}
/* Makes room and says how much is taken: by archives that are still kept, and
 * by whatever cannot be verified. */
struct taken { int64_t count, bytes; };
static bool make_room(const struct event_stream *stream, const struct archives *all, const struct event_limits *limits, struct taken *taken) {
    int64_t now = (int64_t)time(NULL); bool good = true;
    for (int i = 0; good && i < all->count; i++) {
        const char *name = all->entries[i]->d_name; struct archive archive; struct event_log log = {0};
        if (ends(name, ".meta")) {
            if (!has_archive(all, name)) { taken->count++; taken->bytes = limits->archive_bytes; }
            continue;
        }
        if (!archive_read(&archive, &log, all, name, stream)) { taken->count++; taken->bytes = limits->archive_bytes; }
        else if (archive.numbers[EXPIRES] > now) { taken->count++; taken->bytes += archive.numbers[BYTES]; }
        else good = limits->dry_run || expire(all, &archive);
        event_log_free(&log);
    }
    return good;
}

static bool name_archive(struct archive *archive, const char *directory, const char *stem, int again) {
    char suffix[16] = "";
    if (again && f_format(suffix, sizeof(suffix), "-%d", again)) return false;
    return !f_format(archive->path, sizeof(archive->path), "%s/%s%s.jsonl", directory, stem, suffix);
}
static bool free_name(struct archive *archive, const char *directory) {
    char when[32], stem[160]; time_t now = time(NULL); struct tm local; struct stat st;
    if (!localtime_r(&now, &local) || !strftime(when, sizeof(when), "%Y%m%dT%H%M%S", &local)) return false;
    if (f_format(stem, sizeof(stem), "events-%s-%ld-%" PRId64 "-%" PRId64, when, (long)getpid(), archive->numbers[FIRST], archive->numbers[LAST])) return false;
    for (int i = 0; i < 1000 && name_archive(archive, directory, stem, i); i++) if (lstat(archive->path, &st)) return errno == ENOENT;
    return false;
}
static bool archive_write(struct archive *archive, const struct event_stream *stream, const struct event_log *log, size_t count) {
    struct hydra_text text = {0}; char path[F_PATH], *meta; const int64_t *n = archive->numbers; bool done;
    f_sha256_text(log->bytes, (size_t)n[BYTES], archive->sha256);
    hydra_text_format(&text, "schema_version=1\nstream_id=%s/%s\n", stream->project, stream->head);
    for (int i = 0; i < NUMBERS; i++) hydra_text_format(&text, "%s=%" PRId64 "\n", number_names[i], n[i]);
    hydra_text_format(&text, "sha256=%s\n", archive->sha256);
    meta = hydra_text_take(&text);
    done = meta && !f_format(path, sizeof(path), "%s.meta", archive->path) && !f_write(archive->path, log->bytes, (size_t)n[BYTES], false) &&
        !f_write(path, meta, strlen(meta), true) && event_log_keep_from(log, stream->file, count);
    free(meta);
    return done || refuse("the events could not be archived");
}
/* Archives the first count events of the log. */
static bool archive_first(const struct event_stream *stream, const struct event_log *log, size_t count, const struct archives *all, const struct event_limits *limits) {
    const char *end = count < log->count ? log->lines[count].text : log->bytes + log->size;
    struct archive archive = {.numbers = {0}}; struct taken taken = {0, 0}; int64_t now = (int64_t)time(NULL), *n = archive.numbers;
    n[FIRST] = log->lines[0].sequence; n[LAST] = log->lines[count - 1].sequence; n[CREATED] = now; n[EXPIRES] = now + limits->archive_seconds;
    n[BYTES] = (int64_t)(end - log->bytes); n[COUNT] = (int64_t)count;
    if (!make_room(stream, all, limits, &taken)) return false;
    if (taken.count >= limits->archives || taken.bytes + n[BYTES] > limits->archive_bytes)
        return refuse("event archive capacity is protected by unexpired or unverifiable archives; increase limits or reconcile them");
    if (!free_name(&archive, all->directory)) return refuse("the event archive has no free name");
    if (limits->dry_run) { printf("Archive: would-archive\t%s\t%" PRId64 "-%" PRId64 "\t%" PRId64 "\n", archive.path, n[FIRST], n[LAST], n[EXPIRES]); return true; }
    if (f_mkdirs(all->directory) || !archive_write(&archive, stream, log, count)) return false;
    printf("Archive: %s\n", archive.path);
    return true;
}
bool event_retain(const struct event_stream *stream, const struct event_limits *limits) {
    struct event_log log = {0}; struct archives all; bool found = false, done = false;
    if (!regular(stream->file)) return refuse("the head has no event log that can be read");
    if (!archives_list(&all, stream)) return false;
    if (event_log_read(&log, stream->file, false)) {
        if (!event_log_matches(&log, stream)) (void)refuse("the log holds events of another head");
        else if ((done = finish_interrupted(stream, &log, &all, limits->dry_run, &found)) && !(found && limits->dry_run) && (int64_t)log.count > limits->keep_events)
            done = archive_first(stream, &log, log.count - (size_t)limits->keep_events, &all, limits);
    }
    event_log_free(&log); archives_free(&all);
    return done;
}
