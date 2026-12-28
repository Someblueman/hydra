#include "fleet/sessions/sessions.h"
#include "fleet/events/events.h"
#include "fleet/state/heads.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Activity of an open session that is older is folded into its checkpoint. */
#define HORIZON_SECONDS 3600
/* A pass over the project: how often, over how many heads, and when it starts
 * no other one: an observer gives a report ten seconds. */
#define PASS_SECONDS 600
#define PASS_HEADS 64U
#define PASS_BUDGET_SECONDS 5
/* Every file is read, however large: what is made of it brings it back within
 * the bounds of the statistics. */
#define LARGEST (1024U * 1024U * 1024U)

/* What a look at a head found, and whether it is to be done. */
struct work { bool act, due, failed; };

/* Removes activity of an instance up to a number, and with all its checkpoint. */
static void clear(struct work *work, const char *directory, bool all, int64_t through) {
    char path[F_PATH];
    if (f_path(path, sizeof(path), directory, "session-checkpoint") || (all && unlink(path) && f_present(path) != F_MISSING)) work->failed = true;
    if (f_path(path, sizeof(path), directory, "activity.jsonl") || !event_drop(path, through)) work->failed = true;
}
/* The session as it was before the horizon, when that is more than its
 * checkpoint says. */
static const struct session *foldable(const struct session_head *head, const struct session *session) {
    const struct session *before = head->before;
    while (before && strcmp(before->id, session->id)) before = before->next;
    return before && !session->damaged && before->activities > session->activities ? before : NULL;
}
static void session_do(struct work *work, const struct session_head *head, const struct session *session) {
    const struct session *before; char directory[F_PATH]; bool over = session->finished && (session->started == SESSION_UNKNOWN || session_coverage_final(head->reading, session->ended));
    if (!session->counted || session->dropped || (!(before = foldable(head, session)) && !over)) return;
    work->due = true;
    if (!work->act) return;
    if (f_format(directory, sizeof(directory), "%s/instances/%s", head->directory, session->id)) work->failed = true;
    else if (over && session_summary_save(head, session)) clear(work, directory, true, SESSION_TIME_MAX);
    else if (!over && session_checkpoint_save(before, directory)) clear(work, directory, false, before->activities);
    else work->failed = true;
}
/* Files that a summary has made unnecessary. */
static void leftovers_do(struct work *work, struct session_head *head) {
    for (size_t i = 0; i < head->log_count; i++) {
        const struct session_activity_log *log = &head->logs[i]; char directory[F_PATH];
        if ((!log->text && !log->checkpoint) || !session_of(head, log->id) || !session_of(head, log->id)->summarised) continue;
        work->due = true;
        if (work->act && !f_format(directory, sizeof(directory), "%s/instances/%s", head->directory, log->id)) clear(work, directory, true, SESSION_TIME_MAX);
    }
}
static struct work head_do(const char *project, const char *id, int64_t now, bool act) {
    struct session_reading reading; struct session_head head; struct work work = {.act = act}; char summaries[F_PATH];
    if (!session_reading_open(&reading, project, now) || f_path(summaries, sizeof(summaries), project, "sessions") || session_link(summaries) || f_mkdirs(summaries)) {
        session_reading_close(&reading);
        return (struct work){.due = true, .failed = true};
    }
    reading.horizon = reading.coverage_damaged ? -1 : now - HORIZON_SECONDS; reading.largest = LARGEST;
    if (!session_head_load(&head, &reading, id)) work = (struct work){.due = true, .failed = true};
    else if (!reading.coverage_damaged) {
        for (const struct session *session = head.first; session; session = session->next) if (!session->summarised) session_do(&work, &head, session);
        leftovers_do(&work, &head);
    }
    session_head_free(&head); session_reading_close(&reading);
    return work;
}
bool sessions_maintain_head(const char *project, const char *head, int64_t now) {
    struct event_stream stream; char directory[F_PATH], lock[160]; bool done = false; struct work work;
    if (!event_stream_of(&stream, project, head) || f_format(directory, sizeof(directory), "%s/projects/%s", f_state_root(), project)) return false;
    if (f_present(stream.directory) == F_MISSING) return true;
    /* Most heads have nothing due. Looking first spares them the locks; whatever
     * is found is decided again under these. */
    if (!(work = head_do(directory, head, now, false)).due) return true;
    if (work.failed || f_format(lock, sizeof(lock), "activity_%s_%s", project, head) || !f_lock(lock, "summarise sessions")) return false;
    if (event_lock(&stream, "summarise sessions")) {
        done = !head_do(directory, head, now, true).failed;
        event_unlock(&stream);
    }
    f_unlock(lock);
    return done;
}
void session_ended_maintain(const char *project, const char *head) {
    if (!sessions_maintain_head(project, head, (int64_t)time(NULL))) { /* as sessions.h says */ }
}

/* --- a pass over a project --- */

static bool keeps_activity(const char *heads, const char *head) {
    char directory[F_PATH]; struct f_names names; bool found = false;
    if (f_format(directory, sizeof(directory), "%s/%s/instances", heads, head) || !f_names_load(&names, directory, "instance_")) return false;
    for (size_t i = 0; !found && i < names.count; i++) {
        char instance[F_PATH];
        found = !f_path(instance, sizeof(instance), directory, names.names[i]) && (f_record_file(instance, "activity.jsonl") || f_record_file(instance, "session-checkpoint"));
    }
    f_names_free(&names);
    return found;
}
/* The stamp: when the last pass began, and at which head the next one begins. */
struct stamp { int64_t when, next; };
static struct stamp stamp_load(const char *directory) {
    struct stamp stamp = {-1, 0}; char path[F_PATH], *text = f_path(path, sizeof(path), directory, "maintained") ? NULL : f_read(path, 4096), *second;
    if (text) {
        second = text + strcspn(text, "\n"); if (*second) *second++ = '\0';
        second[strcspn(second, "\n")] = '\0';
        stamp.when = event_number(text, SESSION_TIME_MAX); stamp.next = event_number(second, SESSION_TIME_MAX);
        if (stamp.next < 0) stamp.next = 0;
    }
    free(text);
    return stamp;
}
static bool stamp_save(const char *directory, int64_t when, int64_t next) {
    char text[64], path[F_PATH];
    return !f_format(text, sizeof(text), "%" PRId64 "\n%" PRId64 "\n", when, next) && !f_path(path, sizeof(path), directory, "maintained") && !f_write(path, text, strlen(text), true);
}
/* How many heads it went through. */
static size_t pass(const char *project, const struct f_names *heads, int64_t next, int64_t now) {
    time_t began = time(NULL); size_t done = 0;
    while (done < heads->count && done < PASS_HEADS && time(NULL) - began < PASS_BUDGET_SECONDS && !f_stopped) {
        const char *head = heads->names[((size_t)next + done) % heads->count];
        if (!sessions_maintain_head(project, head, now)) { /* the next pass comes to it again */ }
        done++;
    }
    return done;
}
bool sessions_maintain(const char *project, int64_t now) {
    char records[F_PATH], activity[F_PATH], directory[F_PATH]; struct stamp stamp; struct f_names heads; size_t kept = 0, done; bool saved;
    if (f_format(records, sizeof(records), "%s/projects/%s", f_state_root(), project) || f_path(activity, sizeof(activity), records, "activity") || f_path(directory, sizeof(directory), records, "heads")) return false;
    if (!session_real_directory(activity) || session_link_in(activity, "maintained")) return true;
    stamp = stamp_load(activity);
    if (stamp.when >= 0 && stamp.when <= now && now - stamp.when < PASS_SECONDS) return true;
    if (!stamp_save(activity, now, stamp.next)) return false;
    if (!f_names_load(&heads, directory, "head_")) { f_names_free(&heads); return false; }
    for (size_t i = 0; i < heads.count; i++) {
        if (f_valid_id(heads.names[i], "head_") && keeps_activity(directory, heads.names[i])) { char *name = heads.names[kept]; heads.names[kept++] = heads.names[i]; heads.names[i] = name; }
    }
    done = pass(project, &(struct f_names){heads.names, kept}, stamp.next, now);
    saved = stamp_save(activity, now, (stamp.next + (int64_t)done) % SESSION_TIME_MAX);
    f_names_free(&heads);
    return saved;
}

int sessions_command(int argc, char **argv) {
    char project[64], *text; size_t count; int64_t now = argc > 1 ? event_number(argv[1], SESSION_TIME_MAX) : (int64_t)time(NULL);
    if (now < 0 || !f_project_id(project)) return 2;
    if (argc >= 1 && argc <= 2 && !strcmp(argv[0], "rows")) {
        if ((text = session_rows(project, now, &count))) fputs(text, stdout);
        free(text);
        return text ? 0 : 1;
    }
    if (argc < 1 || argc > 3 || strcmp(argv[0], "maintain")) return 2;
    return !(argc == 3 ? sessions_maintain_head(project, argv[2], now) : sessions_maintain(project, now));
}
