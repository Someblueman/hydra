#include "fleet/transport/standing.h"
#include "fleet/transport/refresh.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/parallel.h"
#include "fleet/support/process.h"
#include <fcntl.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* A host is not waited for again after an answer that took longer. */
#define SLOW_MS 1000
/* A recorded answer of a slow host is shown for as long; past that, as when
 * the control centre was closed meanwhile, the host is waited for. */
#define SHOWN_SECONDS 10
/* The longest time between two questions to a host that does not answer. With
 * the time to answer and a refresh before and after it, a host that is back
 * is seen within 30 seconds. */
#define REST_SECONDS 20

static bool envelope(json_object *value) { return json_object_is_type(f_field(value, "ok"), json_type_boolean); }
#define ROW(name, lacks) {.key = name, .kind = F_RECORD, .may_lack = lacks, .fits = envelope, .says = "must be an answer"}
#define SECONDS(name) {.key = name, .kind = F_NUMBER, .most = INT64_MAX}
static const struct f_shape standing_shape = {.members = (const struct f_member[]){
    {.key = "schema_version", .kind = F_NUMBER, .least = 1, .most = 1}, {.key = "alias", .kind = F_TEXT},
    SECONDS("asked_at"), SECONDS("failing_since"), SECONDS("confirmed_at"),
    ROW("failure", true), ROW("listed", true), ROW("observed", true), {.key = NULL}}};
#undef ROW
#undef SECONDS

static int beside(char path[F_PATH], const char *name, const char *suffix) {
    char directory[F_PATH], filename[160];
    if (!f_name(name) || f_format(filename, sizeof(filename), "%s%s", name, suffix)) return -1;
    return f_path(directory, sizeof(directory), f_home, "fleet/standing") || f_path(path, F_PATH, directory, filename) ? -1 : 0;
}
/* What the answers of a host depend on: a record made for another
 * destination under the same name says nothing. */
static void alias_digest(const struct f_remote *remote, char digest[65]) {
    const char *const parts[] = {remote->name, remote->target, remote->principal, remote->ssh_config, remote->hydra, remote->home};
    struct f_sha256 hash; size_t i;
    f_sha256_init(&hash);
    for (i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) f_sha256_update(&hash, parts[i], strlen(parts[i]) + 1);
    f_sha256_final(&hash, digest);
}
json_object *f_standing_load(const struct f_remote *remote, const char *suffix, const struct f_shape *shape) {
    char path[F_PATH], directory[F_PATH], digest[65]; json_object *record = NULL;
    if (beside(path, remote->name, suffix) || f_path(directory, sizeof(directory), f_home, "fleet/standing") ||
        !f_private_entry(directory, true) || !f_private_entry(path, false) ||
        f_load_json(path, F_LIMIT, &record) != F_FOUND) return NULL;
    alias_digest(remote, digest);
    if (f_shape_fits(record, shape, NULL) && !strcmp(f_string(record, "alias"), digest)) return record;
    json_object_put(record); return NULL;
}
void f_standing_save(const struct f_remote *remote, const char *suffix, json_object *record) {
    char path[F_PATH], directory[F_PATH], digest[65]; const char *text;
    alias_digest(remote, digest);
    json_object_object_add(record, "schema_version", json_object_new_int(1)); f_string_add(record, "alias", digest);
    text = json_object_to_json_string_ext(record, JSON_C_TO_STRING_PLAIN);
    if (beside(path, remote->name, suffix) || f_path(directory, sizeof(directory), f_home, "fleet/standing") ||
        f_mkdirs(directory) || !f_private_entry(directory, true)) return;
    (void)f_write(path, text, strlen(text), true);
}
void f_standing_drop(const char *name, const char *suffix) {
    char path[F_PATH];
    if (!beside(path, name, suffix)) unlink(path);
}
/* Without its lock file a question asked in the background no longer counts
 * (still_counts), so that goes before the record it might write. */
void f_standing_forget(const char *name) {
    f_standing_drop(name, ".lock"); f_standing_drop(name, ".json"); f_standing_drop(name, F_ANSWER);
}
static json_object *standing_read(const struct f_remote *remote) {
    json_object *record = f_standing_load(remote, ".json", &standing_shape);
    if (f_field(record, "failure") || (f_field(record, "listed") && f_field(record, "observed"))) return record;
    json_object_put(record); return NULL;
}
/* Held by the process that asks a host nobody waits for. */
static int take_turn(const char *name) {
    char path[F_PATH]; int fd;
    if (beside(path, name, ".lock") || (fd = open(path, O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600)) < 0) return -1;
    if (!flock(fd, LOCK_EX | LOCK_NB)) return fd;
    close(fd); return -1;
}
/* Whether what the holder of this turn learns still counts: no when somebody
 * else had an answer meanwhile, or the alias was removed or replaced. */
static bool still_counts(const char *name, int turn) {
    char path[F_PATH]; struct stat held, named;
    return !beside(path, name, ".lock") && !fstat(turn, &held) && !lstat(path, &named) &&
        held.st_dev == named.st_dev && held.st_ino == named.st_ino;
}
static bool being_asked(const char *name) {
    int turn = take_turn(name);
    if (turn >= 0) close(turn);
    return turn < 0;
}
/* Only a host that could not be reached rests. One that refuses, or answers
 * with an error, answers. */
static bool unreached(json_object *listed) {
    static const char *const codes[] = {"offline", "timeout", NULL};
    return f_listed(codes, f_string(f_field(listed, "error"), "code"));
}
static int64_t number(json_object *record, const char *key) { return json_object_get_int64(f_field(record, key)); }

/* A quick answer: the host is waited for again. The lock goes first, see
 * f_standing_forget. */
static void in_good_standing(const char *name) { f_standing_drop(name, ".lock"); f_standing_drop(name, ".json"); }
static int64_t failing_since(const struct f_remote *remote, int64_t now) {
    json_object *previous = standing_read(remote); int64_t since = f_field(previous, "failure") ? number(previous, "failing_since") : now;
    json_object_put(previous);
    return since;
}
/* Records the answer in rows, to a question that took so many milliseconds.
 * turn is that of a question in the background, or -1. */
static void standing_note(const struct f_remote *remote, json_object *rows, long took, int turn) {
    json_object *listed = f_field(rows, "listed"), *record;
    int64_t now = (int64_t)time(NULL); bool failed = unreached(listed);
    /* An interrupted question says nothing about the host. */
    if (f_stopped) return;
    if (turn >= 0 && !still_counts(remote->name, turn)) return;
    if (!failed && took <= SLOW_MS) { in_good_standing(remote->name); return; }
    if (!failed && turn < 0) f_standing_drop(remote->name, ".lock");
    record = json_object_new_object();
    f_int_add(record, "asked_at", now);
    f_int_add(record, "failing_since", failed ? failing_since(remote, now) : 0);
    f_int_add(record, "confirmed_at", now);
    if (failed) f_copy_field(record, "failure", rows, "listed");
    else { f_copy_field(record, "listed", rows, "listed"); f_copy_field(record, "observed", rows, "observed"); }
    f_standing_save(remote, ".json", record);
    /* An answer that came while this was written has removed the lock first. */
    if (turn >= 0 && !still_counts(remote->name, turn)) f_standing_drop(remote->name, ".json");
    json_object_put(record);
}
static json_object *rows_of(json_object *listed, json_object *observed, int64_t confirmed) {
    json_object *rows = json_object_new_object();
    json_object_object_add(rows, "listed", listed); json_object_object_add(rows, "observed", observed);
    f_int_add(rows, "confirmed_at", confirmed);
    return rows;
}
static json_object *ask(const struct f_remote *remote, unsigned seconds, int turn) {
    long started = f_milliseconds(); json_object *listed = NULL, *rows;
    json_object *observed = f_refresh_ask(remote, seconds, &listed);
    rows = rows_of(listed, observed, (int64_t)time(NULL));
    standing_note(remote, rows, f_milliseconds() - started, turn);
    return rows;
}
/* A host that does not answer is asked again at once, then after as long as
 * it has been away, up to REST_SECONDS. */
static bool rested(json_object *record, int64_t now) {
    int64_t asked = number(record, "asked_at"), away = asked - number(record, "failing_since");
    return now < asked || now - asked >= (away < REST_SECONDS ? away : REST_SECONDS);
}
/* The rows to show without waiting for the host, or NULL to ask it. */
static json_object *recorded_rows(const struct f_remote *remote) {
    json_object *record = standing_read(remote), *failure = f_field(record, "failure"), *rows = NULL;
    int64_t now = (int64_t)time(NULL), confirmed = number(record, "confirmed_at"); bool due = false;
    if (failure) {
        rows = rows_of(json_object_get(failure), f_parse(json_object_to_json_string_ext(failure, JSON_C_TO_STRING_PLAIN)), confirmed);
        due = rested(record, now);
    } else if (record && now >= confirmed && now - confirmed <= SHOWN_SECONDS) {
        rows = rows_of(json_object_get(f_field(record, "listed")), json_object_get(f_field(record, "observed")), confirmed);
        due = true;
    }
    if (due && !being_asked(remote->name)) json_object_object_add(rows, "due", json_object_new_boolean(true));
    json_object_put(record);
    return rows;
}
json_object *f_standing_rows(const struct f_remote *remote, unsigned seconds, bool now) {
    json_object *rows = now ? NULL : recorded_rows(remote);
    return rows ? rows : ask(remote, seconds, -1);
}

struct later { json_object *names; unsigned seconds; };
static json_object *ask_one(void *context, size_t item) {
    const struct later *later = context; const char *name = f_text(json_object_array_get_idx(later->names, item));
    struct f_remote remote; int turn;
    /* A revoked alias does not load. */
    if (f_remote_load(name, &remote) || (turn = take_turn(name)) < 0) return NULL;
    json_object_put(ask(&remote, later->seconds, turn));
    /* Removed meanwhile: keep nothing of its answer. */
    if (f_remote_load(name, &remote)) f_standing_forget(name);
    close(turn);
    return NULL;
}
void f_standing_ask_later(json_object *names, unsigned seconds) {
    struct later later = {names, seconds}; size_t count = json_object_array_length(names); int null_fd;
    if (!count || f_stopped) return;
    fflush(stdout);
    if (fork()) return;
    /* A session of its own, away from the caller's output: the caller ends,
     * and whoever reads from it sees the end, while the hosts are asked. */
    signal(SIGHUP, SIG_IGN);
    null_fd = open("/dev/null", O_RDWR);
    if (setsid() < 0 || null_fd < 0 || dup2(null_fd, 0) < 0 || dup2(null_fd, 1) < 0 || dup2(null_fd, 2) < 0) _exit(1);
    if (null_fd > 2) close(null_fd);
    json_object_put(f_parallel(count, F_PARALLEL, F_LIMIT, ask_one, &later));
    _exit(0);
}
