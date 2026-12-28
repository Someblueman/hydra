#include "fleet/admission/admission.h"
#include "fleet/state/locks.h"
#include "fleet/support/files.h"
#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

/* Finished requests are kept for 30 days, at most the 256 that changed last. */
#define KEEP_SECONDS 2592000LL
#define KEEP_FINISHED 256U
#define SUFFIX ".request"
#define RECORD_LIMIT 4096U
const char *const admission_state_names[ADMISSION_STATES] = {"queued", "reserved", "unknown", "released", "cancelled", "expired", "refused"};

bool admission_token(const char *text) { return f_name(text) && strlen(text) < ADMISSION_TOKEN; }
int64_t admission_number(const char *text) {
    size_t digits = strspn(text, "0123456789");
    return !digits || text[digits] || digits > 12 || (digits > 1 && *text == '0') ? -1 : strtoll(text, NULL, 10);
}
bool admission_labels(const char *text) {
    char label[ADMISSION_TOKEN];
    if (!strcmp(text, "-")) return true;
    if (strlen(text) >= ADMISSION_LABELS) return false;
    for (;; text++) {
        size_t length = strcspn(text, ",");
        if (length >= sizeof(label)) return false;
        memcpy(label, text, length); label[length] = '\0';
        if (!admission_token(label)) return false;
        if (!*(text += length)) return true;
    }
}

static bool private_directory(const char *path) {
    struct stat st;
    return !lstat(path, &st) && S_ISDIR(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & (S_IWGRP | S_IWOTH));
}
/* An execution waits for the lock up to its queue deadline, so that many of
 * them take turns; anything else gives up after two seconds. */
static long lock_attempts(void) {
    const char *text = getenv("HYDRA_ADMISSION_LOCK_SECONDS"); int64_t seconds = text ? admission_number(text) : -1;
    return seconds > 2 && seconds < 1000000 ? (long)seconds * 20 : 40;
}
static int64_t *policy_number(struct admission_policy *policy, const char *name) {
    if (!strcmp(name, "host_limit")) return &policy->host_limit;
    if (!strcmp(name, "project_limit")) return &policy->project_limit;
    if (!strcmp(name, "disk_floor_kb")) return &policy->disk_floor_kb;
    return strcmp(name, "queue_limit") ? NULL : &policy->queue_limit;
}
static bool policy_line(struct admission_policy *policy, char *line) {
    char *value = strchr(line, '='); int64_t *number;
    if (!value) return false;
    *value++ = '\0';
    if (!strcmp(line, "labels")) return !*policy->labels && admission_labels(value) && !f_copy(policy->labels, sizeof(policy->labels), value);
    return (number = policy_number(policy, line)) && *number < 0 && (*number = admission_number(value)) >= 0;
}
/* Every name must be there once: a missing limit is not "no limit". */
static bool policy_read(struct admission *a) {
    char path[F_PATH], *text, *line, *next; struct stat st; struct admission_policy *p = &a->policy; bool good = true;
    *p = (struct admission_policy){0, 0, 0, 128, "-"};
    if (f_path(path, sizeof(path), a->directory, "policy")) return false;
    if (lstat(path, &st)) return errno == ENOENT;
    if (!S_ISREG(st.st_mode) || !(text = f_read(path, RECORD_LIMIT))) return false;
    *p = (struct admission_policy){-1, -1, -1, -1, ""};
    for (line = text; good && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = '\0';
        good = policy_line(p, line);
    }
    free(text);
    return good && p->host_limit >= 0 && p->project_limit >= 0 && p->disk_floor_kb >= 0 && p->queue_limit >= 0 && *p->labels;
}
void admission_policy_now(struct admission_policy *policy) {
    struct admission a;
    if (f_path(a.directory, sizeof(a.directory), f_home, "admission") || !policy_read(&a)) a.policy = (struct admission_policy){0, 0, 0, 128, "-"};
    *policy = a.policy;
}
bool admission_configure(const struct admission *a, const struct admission_policy *p) {
    struct hydra_text text = {0}; char path[F_PATH], *bytes; bool done;
    hydra_text_format(&text, "host_limit=%" PRId64 "\nproject_limit=%" PRId64 "\ndisk_floor_kb=%" PRId64 "\nqueue_limit=%" PRId64 "\nlabels=%s\n",
        p->host_limit, p->project_limit, p->disk_floor_kb, p->queue_limit, p->labels);
    bytes = hydra_text_take(&text);
    done = bytes && !f_path(path, sizeof(path), a->directory, "policy") && !f_write(path, bytes, strlen(bytes), true);
    free(bytes);
    return done;
}
static const char *problem_of(struct admission *a) {
    struct statvfs disk; char lock[F_PATH];
    if (!private_directory(f_home)) return "HYDRA_HOME must be owned by you and not group- or world-writable";
    if (f_path(a->directory, sizeof(a->directory), f_home, "admission") || (mkdir(a->directory, 0700) && errno != EEXIST) || !private_directory(a->directory))
        return "HYDRA_HOME/admission must be a directory owned by you and not group- or world-writable";
    if (f_path(lock, sizeof(lock), a->directory, "lock") || !f_lock_at(lock, "admission", lock_attempts())) return "the admission lock is held";
    if (f_copy(a->lock, sizeof(a->lock), lock)) return "the admission lock is held";
    a->now = (int64_t)time(NULL);
    if (!policy_read(a)) return "the admission policy is invalid";
    if (statvfs(a->directory, &disk)) return "free disk space is unknown";
    a->disk_free_kb = (int64_t)((double)disk.f_bavail * (double)disk.f_frsize / 1024.0);
    return NULL;
}
bool admission_open(struct admission *a, const char **problem) {
    *a = (struct admission){.next = 1};
    return !(*problem = problem_of(a));
}
void admission_close(struct admission *a) {
    if (*a->lock) f_unlock_at(a->lock);
    free(a->requests);
    *a = (struct admission){.next = 1};
}

static bool record_path(const struct admission *a, const char *id, char path[F_PATH]) { return !f_format(path, F_PATH, "%s/%s" SUFFIX, a->directory, id); }
bool admission_exists(const struct admission *a, const char *id) {
    char path[F_PATH]; struct stat st;
    return !record_path(a, id, path) || !lstat(path, &st) || errno != ENOENT;
}
static bool state_read(const char *name, enum admission_state *state) {
    for (int i = 0; i < ADMISSION_STATES; i++) if (!strcmp(name, admission_state_names[i])) { *state = (enum admission_state)i; return true; }
    return false;
}
/* Seven words with one space between them and one newline at the end. */
static bool record_parse(char *text, struct admission_request *r) {
    char *words[7], *at = text; size_t length = strlen(text);
    if (!length || text[length - 1] != '\n') return false;
    text[length - 1] = '\0';
    for (int i = 0; i < 7; i++) {
        words[i] = at; at += strcspn(at, " \n");
        if (at == words[i] || (i < 6 ? *at != ' ' : *at != '\0')) return false;
        *at++ = '\0';
    }
    r->requested = admission_number(words[2]); r->deadline = admission_number(words[3]); r->sequence = admission_number(words[4]);
    return admission_token(words[0]) && state_read(words[1], &r->state) && r->requested >= 0 && r->deadline >= 0 && r->sequence >= 0 && admission_labels(words[5]) &&
        admission_token(words[6]) && !f_copy(r->project, sizeof(r->project), words[0]) && !f_copy(r->labels, sizeof(r->labels), words[5]) &&
        !f_copy(r->reason, sizeof(r->reason), words[6]);
}
bool admission_read(const struct admission *a, const char *id, struct admission_request *request) {
    char path[F_PATH], *text; struct stat st; bool good;
    *request = (struct admission_request){.changed = 0};
    if (!admission_token(id) || f_copy(request->id, sizeof(request->id), id) || !record_path(a, id, path) || lstat(path, &st) || !S_ISREG(st.st_mode) ||
        !(text = f_read(path, RECORD_LIMIT))) return false;
    request->changed = st.st_mtime;
    good = record_parse(text, request);
    free(text);
    return good;
}
bool admission_write(const struct admission *a, const struct admission_request *r) {
    struct hydra_text text = {0}; char path[F_PATH], *bytes; bool done;
    hydra_text_format(&text, "%s %s %" PRId64 " %" PRId64 " %" PRId64 " %s %s\n", r->project, admission_state_names[r->state], r->requested, r->deadline, r->sequence, r->labels, r->reason);
    bytes = hydra_text_take(&text);
    done = bytes && record_path(a, r->id, path) && !f_write(path, bytes, strlen(bytes), true);
    free(bytes);
    return done;
}
struct admission_request *admission_find(struct admission *a, const char *id) {
    for (size_t i = 0; i < a->count; i++) if (!strcmp(a->requests[i].id, id)) return &a->requests[i];
    return NULL;
}

static bool holds_place(const struct admission_request *r) { return r->state == ADMISSION_RESERVED || r->state == ADMISSION_UNKNOWN; }
static bool expire(const struct admission *a, struct admission_request *r) {
    if (r->state != ADMISSION_QUEUED || (a->now < r->deadline && a->now >= r->requested)) return true;
    r->state = ADMISSION_EXPIRED;
    return !f_copy(r->reason, sizeof(r->reason), "queue_deadline") && admission_write(a, r);
}
static void tally(struct admission *a, const struct admission_request *r) {
    if (r->sequence >= a->next) a->next = r->sequence + 1;
    if (holds_place(r)) a->reserved++;
    if (r->state != ADMISSION_QUEUED) return;
    a->queued++;
    if (!a->first || r->sequence < a->first) a->first = r->sequence;
}
static int newest_first(const void *left, const void *right) {
    const struct admission_request *const *a = left, *const *b = right;
    if ((*a)->changed != (*b)->changed) return (*a)->changed < (*b)->changed ? 1 : -1;
    return strcmp((*a)->id, (*b)->id);
}
/* Removes old finished requests. The one with the highest number stays, so
 * that numbers never repeat. */
static void prune(struct admission *a, const char *keep) {
    const struct admission_request **finished = malloc((a->count ? a->count : 1U) * sizeof(*finished)); size_t count = 0; char path[F_PATH];
    for (size_t i = 0; finished && i < a->count; i++) {
        const struct admission_request *r = &a->requests[i];
        if (r->state != ADMISSION_QUEUED && !holds_place(r) && r->sequence + 1 != a->next && !(keep && !strcmp(keep, r->id))) finished[count++] = r;
    }
    if (count) qsort(finished, count, sizeof(*finished), newest_first);
    for (size_t i = 0; i < count; i++)
        if ((i >= KEEP_FINISHED || a->now - (int64_t)finished[i]->changed >= KEEP_SECONDS) && record_path(a, finished[i]->id, path) && !unlink(path))
            a->requests[finished[i] - a->requests].id[0] = '\0';
    free(finished);
}
static int is_record(const struct dirent *entry) {
    size_t length = strlen(entry->d_name), suffix = strlen(SUFFIX);
    return entry->d_name[0] != '.' && length > suffix && !strcmp(entry->d_name + length - suffix, SUFFIX);
}
static bool load(struct admission *a, char *name) {
    struct admission_request *r = &a->requests[a->count];
    name[strlen(name) - strlen(SUFFIX)] = '\0';
    if (!admission_read(a, name, r) || !expire(a, r)) return false;
    a->count++;
    tally(a, r);
    return true;
}
bool admission_scan(struct admission *a, const char *keep) {
    struct dirent **entries; int count = scandir(a->directory, &entries, is_record, alphasort); bool good = count >= 0;
    if (!good) return false;
    a->requests = calloc(count ? (size_t)count : 1U, sizeof(*a->requests));
    good = a->requests != NULL;
    for (int i = 0; i < count; i++) {
        good = good && load(a, entries[i]->d_name);
        free(entries[i]);
    }
    free(entries);
    if (good) prune(a, keep);
    return good;
}

/* Whether every label in wanted is one of the computer's. */
static bool compatible(const char *wanted, const char *own) {
    if (!strcmp(wanted, "-")) return true;
    for (;; wanted++) {
        size_t length = strcspn(wanted, ","); const char *at = own;
        while (strcspn(at, ",") != length || strncmp(at, wanted, length)) {
            at += strcspn(at, ",");
            if (!*at++) return false;
        }
        if (!*(wanted += length)) return true;
    }
}
static const char *obstacle(const struct admission *a, const struct admission_request *request) {
    const struct admission_policy *p = &a->policy; int64_t project = 0;
    if (a->first && a->first != request->sequence) return "fifo";
    if (p->host_limit && a->reserved >= p->host_limit) return "host_limit";
    for (size_t i = 0; i < a->count; i++) project += holds_place(&a->requests[i]) && !strcmp(a->requests[i].project, request->project);
    if (p->project_limit && project >= p->project_limit) return "project_limit";
    return a->disk_free_kb < p->disk_floor_kb ? "disk_floor" : NULL;
}
bool admission_claim(struct admission *a, struct admission_request *request) {
    const char *reason; enum admission_state state = ADMISSION_QUEUED;
    if (request->state != ADMISSION_QUEUED) return true;
    if (!compatible(request->labels, a->policy.labels)) { state = ADMISSION_REFUSED; reason = "capability_unavailable"; }
    else if (!(reason = obstacle(a, request))) { state = ADMISSION_RESERVED; reason = "admitted"; }
    if (state == ADMISSION_QUEUED && !strcmp(reason, request->reason)) return true;
    request->state = state;
    return !f_copy(request->reason, sizeof(request->reason), reason) && admission_write(a, request);
}
