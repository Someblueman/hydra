#include "fleet/events/events.h"
#include "fleet/state/heads.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* hydra events <verify|tail|filter|repair|retain>, and `hydra-fleet event`,
 * which the shell uses to record events. */
struct options { const char *project, *head, *type, *max_events, *archives, *archive_bytes, *archive_seconds; bool dry_run; };

static int invalid(const char *message) { return f_refuse(false, "events", "invalid_input", message, "run hydra events --help"); }
static int needs_value(const char *option) {
    char message[96];
    return invalid(f_format(message, sizeof(message), "%s requires a value", option) ? "the option requires a value" : message);
}
static int options_read(struct options *o, int argc, char **argv) {
    const struct { const char *name; const char **value; } values[] = {{"--project", &o->project}, {"--head", &o->head}, {"--type", &o->type},
        {"--max-events", &o->max_events}, {"--archive-max-count", &o->archives}, {"--archive-max-bytes", &o->archive_bytes}, {"--archive-keep-seconds", &o->archive_seconds}};
    const size_t count = sizeof(values) / sizeof(values[0]);
    for (int i = 0; i < argc; i++) {
        size_t at = 0;
        if (!strcmp(argv[i], "--dry-run") || !strcmp(argv[i], "--apply")) { o->dry_run = argv[i][2] == 'd'; continue; }
        while (at < count && strcmp(argv[i], values[at].name)) at++;
        if (at == count) return f_refuse_argument(false, "events", argv[i], "run hydra events --help");
        if (i + 1 == argc) return needs_value(argv[i]);
        *values[at].value = argv[++i];
    }
    return 0;
}
/* The head named by the options, or the one whose branch is checked out. */
static bool target(const struct options *o, struct event_stream *stream) {
    char *argv[] = {(char *)"git", (char *)"branch", (char *)"--show-current", NULL}, project[64], *branch; struct f_head head; bool known;
    if (o->project ? f_copy(project, sizeof(project), o->project) : !f_project_id(project)) return false;
    if (o->head) return event_stream_of(stream, project, o->head);
    branch = f_answer_line(argv);
    known = branch && *branch && f_head_of_branch(branch, &head) && !strcmp(head.project, project) && event_stream_of(stream, project, head.id);
    free(branch);
    return known;
}

static int verify(const char *file) {
    struct event_log log; bool good = event_log_read(&log, file, false);
    event_log_free(&log);
    return good ? 0 : 1;
}
static int verify_command(const struct event_stream *stream, const struct options *o) {
    int status = verify(stream->file);
    (void)o;
    if (!status) puts("Events are valid");
    return status;
}
/* The lines that follow start: damaged ones too, which verify names. */
static void print_from(const char *text, const char *wanted) {
    while (*text) {
        const char *end = text + strcspn(text, "\n"), *found = wanted ? strstr(text, wanted) : text;
        if (found && found < end) printf("%.*s\n", (int)(end - text), text);
        text = *end ? end + 1 : end;
    }
}
static char *log_text(const struct event_stream *stream) {
    char *text = f_read(stream->file, 1024U * 1024U * 1024U);
    if (!text) (void)f_refuse(false, "events", "not_found", "the head has no event log that can be read", "name another head with --head, or run hydra list");
    return text;
}
static int tail_command(const struct event_stream *stream, const struct options *o) {
    int64_t left = event_number(o->max_events, EVENT_SEQUENCE_MAX); char *text; const char *from;
    if (left < 0) return invalid("--max-events is not a number of events");
    if (!(text = log_text(stream))) return 1;
    from = text + strlen(text);
    if (from > text && from[-1] == '\n') from--;
    for (; left && from > text; from--) if (from[-1] == '\n' && !--left) break;
    if (event_number(o->max_events, EVENT_SEQUENCE_MAX)) print_from(from, NULL);
    free(text);
    return 0;
}
static int filter_command(const struct event_stream *stream, const struct options *o) {
    char wanted[160], *text;
    if (!o->type || !*o->type || f_format(wanted, sizeof(wanted), "\"type\":\"%s\"", o->type)) {
        fputs("Usage: hydra events filter --type <type>\n", stderr);
        return 1;
    }
    if (!(text = log_text(stream))) return 1;
    print_from(text, wanted);
    free(text);
    return 0;
}

/* Keeps the lines before the first damaged one, and all of the log in a copy
 * beside it. */
static bool repair(const struct event_stream *stream) {
    struct event_log log; char backup[F_PATH]; bool done, whole = event_log_read(&log, stream->file, true); size_t kept = 0;
    if (!log.bytes) { event_log_free(&log); return false; }
    if (log.count) kept = (size_t)(log.lines[log.count - 1].text + log.lines[log.count - 1].length - log.bytes) + 1;
    if (kept > log.size) kept = log.size;
    done = !f_format(backup, sizeof(backup), "%s.corrupt.%lld", stream->file, (long long)time(NULL)) && !f_write(backup, log.bytes, log.size, true) &&
        (whole || !f_write(stream->file, log.bytes, kept, true));
    event_log_free(&log);
    if (done) printf("Corrupt input saved to %s\n", backup);
    return done;
}
static int repair_command(const struct event_stream *stream, const struct options *o) {
    bool done;
    (void)o;
    if (!event_lock(stream, "event repair")) return 1;
    done = repair(stream);
    event_unlock(stream);
    if (!done) fputs("Error: the events could not be repaired\n", stderr);
    return done ? 0 : 1;
}
/* Activity events are in the instances' own logs. They are removed once the
 * summary of their session covers them, which is still the shell's work. */
static void summarise(const struct event_stream *stream) {
    char *argv[] = {(char *)f_hydra, (char *)"adapter", (char *)"sessions", (char *)stream->project, (char *)stream->head, NULL}; struct f_capture cap = {0};
    if (f_run(argv, NULL, 0, 300, &cap) || cap.status) fputs("Warning: session summaries were not brought up to date\n", stderr);
    f_capture_free(&cap);
}
static int retain_command(const struct event_stream *stream, const struct options *o) {
    struct event_limits limits = {event_number(o->max_events, EVENT_SEQUENCE_MAX), event_number(o->archives, 256), event_number(o->archive_bytes, 67108864), event_number(o->archive_seconds, 31536000), o->dry_run};
    bool done;
    if (limits.keep_events < 0) return invalid("--max-events is not a number of events");
    if (limits.archives < 1) return invalid("--archive-max-count is a number from 1 to 256");
    if (limits.archive_bytes < 1024) return invalid("--archive-max-bytes is a number from 1024 to 67108864");
    if (limits.archive_seconds < 1) return invalid("--archive-keep-seconds is a number from 1 to 31536000");
    if (!event_lock(stream, "event retention")) return 1;
    done = event_retain(stream, &limits);
    event_unlock(stream);
    if (done && !limits.dry_run) summarise(stream);
    return done ? 0 : 1;
}
int events_command(int argc, char **argv) {
    static const struct { const char *name; int (*run)(const struct event_stream *stream, const struct options *o); } actions[] = {
        {"verify", verify_command}, {"tail", tail_command}, {"filter", filter_command}, {"repair", repair_command}, {"retain", retain_command}};
    struct options o = {.max_events = "1000", .archives = "32", .archive_bytes = "67108864", .archive_seconds = "2592000"};
    const char *action = argc ? argv[0] : "tail"; struct event_stream stream; size_t at = 0; int status;
    while (at < sizeof(actions) / sizeof(actions[0]) && strcmp(action, actions[at].name)) at++;
    if (at == sizeof(actions) / sizeof(actions[0])) { fputs("Usage: hydra events <verify|tail|filter|repair|retain>\n", stderr); return 1; }
    if (argc && (status = options_read(&o, argc - 1, argv + 1))) return status;
    if (!target(&o, &stream)) return f_refuse(false, "events", "not_found", "no head was found for this branch and project", "name one with --head, or run hydra list");
    return actions[at].run(&stream, &o);
}

/* emit PROJECT HEAD INSTANCE TYPE ACTOR-KIND ACTOR PAYLOAD: a lifecycle event. */
static bool emit(const struct event_stream *stream, char **argv, char id[32]) {
    const struct event_new event = {.instance = argv[0], .type = argv[1], .actor_kind = argv[2], .actor = argv[3], .payload = argv[4], .extra = ""};
    char directory[F_PATH];
    return !f_format(directory, sizeof(directory), "%s/events", stream->directory) && !f_mkdirs(directory) && event_append(stream, stream->file, &event, id);
}
/* activity PROJECT HEAD INSTANCE PAYLOAD: an activity event. It also says which
 * number the head's next lifecycle event has, so that the two logs can be read
 * in the order they were written. */
static bool activity(const struct event_stream *stream, char **argv, char id[32]) {
    char file[F_PATH], extra[64]; int64_t next = event_next_sequence(stream->file);
    const struct event_new event = {.instance = argv[0], .type = "activity.changed", .actor_kind = "observer", .actor = "tmux", .payload = argv[1], .extra = extra};
    if (next < 0) { fputs("Error: the head event log has no valid sequence; repair it before recording activity\n", stderr); return false; }
    return f_valid_id(argv[0], "instance_") && !f_format(extra, sizeof(extra), ",\"head_next_sequence\":%" PRId64, next) &&
        !f_format(file, sizeof(file), "%s/instances/%s/activity.jsonl", stream->directory, argv[0]) && event_append(stream, file, &event, id);
}
static int record(char **argv, bool (*write)(const struct event_stream *stream, char **argv, char id[32])) {
    struct event_stream stream; char id[32]; bool done;
    if (!event_stream_of(&stream, argv[0], argv[1]) || !event_lock(&stream, "event append")) return 1;
    done = write(&stream, argv + 2, id);
    event_unlock(&stream);
    if (done) puts(id);
    return done ? 0 : 1;
}
/* drop FILE THROUGH: removes the events up to a number, which another record
 * now represents. The caller holds the lock. A log without events goes. */
static int drop(const char *file, const char *last) {
    struct event_log log; int64_t through = event_number(last, EVENT_SEQUENCE_MAX); size_t first = 0; bool done;
    if (through < 0) return 1;
    if (f_present(file) == F_MISSING) return 0;
    if ((done = event_log_read(&log, file, true))) {
        while (first < log.count && log.lines[first].sequence <= through) first++;
        if (first) done = event_log_keep_from(&log, file, first);
        if (done && first == log.count) done = !unlink(file);
    }
    event_log_free(&log);
    return done ? 0 : 1;
}
int event_command(int argc, char **argv) {
    if (argc == 8 && !strcmp(argv[0], "emit")) return record(argv + 1, emit);
    if (argc == 5 && !strcmp(argv[0], "activity")) return record(argv + 1, activity);
    if (argc == 2 && !strcmp(argv[0], "verify")) return verify(argv[1]);
    if (argc == 3 && !strcmp(argv[0], "drop")) return drop(argv[1], argv[2]);
    fputs("Usage: hydra-fleet event <emit|activity|verify|drop> <arguments>\n", stderr);
    return 1;
}
