#include "fleet/messages/messages.h"
#include "fleet/state/locks.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define NO_HEAD "no head of this project has that branch"
#define IN_USE "the messages are in use by another process; try again"
#define NOT_WRITTEN "the message store cannot be written"

/* A head's queue while its lock is held. */
struct box { struct f_head head; char lock[160], *instance; };

static bool part(const struct box *box, const char *kind, const char *id, char path[F_PATH]) {
    return !f_format(path, F_PATH, "%s/messages/%s%s%s", box->head.directory, kind, *id ? "/" : "", id);
}
static const char *box_open(struct box *box, const char *branch, const char *operation) {
    const char *const kinds[] = {"queue", "archive", "metadata", "receipts", NULL}; char path[F_PATH];
    memset(box, 0, sizeof(*box));
    if (!f_head_of_branch(branch, &box->head)) return NO_HEAD;
    for (size_t i = 0; kinds[i]; i++) if (!part(box, kinds[i], "", path) || f_mkdirs(path)) return NOT_WRITTEN;
    if (f_format(box->lock, sizeof(box->lock), "messages_%s_%s", box->head.project, box->head.id)) return NOT_WRITTEN;
    if (!f_lock(box->lock, operation)) return IN_USE;
    if ((box->instance = f_head_field(&box->head, "current-instance"))) return NULL;
    f_unlock(box->lock);
    return "out of memory";
}
static void box_close(struct box *box) {
    f_unlock(box->lock);
    free(box->instance);
}
static bool store(const struct box *box, const char *kind, const char *id, struct hydra_text *text) {
    char path[F_PATH], *bytes = hydra_text_take(text);
    bool stored = bytes && part(box, kind, id, path) && !f_write(path, bytes, strlen(bytes), true);
    free(bytes);
    return stored;
}
static bool receipt(const struct box *box, const char *id, const char *status, const char *instance) {
    struct hydra_text text = {0};
    hydra_text_format(&text, "status=%s\nupdated_at=%lld\ntarget_instance=%s\n", status, (long long)time(NULL), instance);
    return store(box, "receipts", id, &text);
}
static bool to_archive(const struct box *box, const char *id) {
    char from[F_PATH], to[F_PATH];
    return part(box, "queue", id, from) && part(box, "archive", id, to) && !rename(from, to);
}

/* The names are SECONDS-NUMBER_SENDER_HASH. The number counts the messages of
 * one second, so that they sort as they were sent; under the lock no two get
 * the same. */
static bool number_used(const struct box *box, const char *order) {
    const char *const kinds[] = {"queue", "archive", "metadata", "receipts", NULL}; size_t length = strlen(order); bool used = false;
    for (size_t i = 0; kinds[i] && !used; i++) {
        char path[F_PATH]; struct dirent *entry; DIR *dir = part(box, kinds[i], "", path) ? opendir(path) : NULL;
        while (dir && !used && (entry = readdir(dir))) used = !strncmp(entry->d_name, order, length);
        if (dir) closedir(dir);
    }
    return used;
}
/* One underscore for each character that is not a plain letter, digit, _ or -. */
static void file_safe(char out[129], const char *sender) {
    size_t used = 0;
    for (const char *p = sender; *p && used < 128; p++) {
        bool plain = strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-", *p) != NULL;
        if (((unsigned char)*p & 0xC0) != 0x80) out[used++] = plain ? *p : '_';
    }
    out[used] = '\0';
}
static bool new_id(const struct box *box, const char *sender, long long now, char id[MESSAGE_ID]) {
    char order[64], safe[129];
    for (unsigned number = 1; number < 100000; number++) {
        if (f_format(order, sizeof(order), "%lld-%05u_", now, number)) return false;
        if (number_used(box, order)) continue;
        file_safe(safe, sender);
        return !f_format(id, MESSAGE_ID, "%s%s_%ld", order, safe, (long)getpid());
    }
    return false;
}
static const char *queue(const struct box *box, const struct message_draft *draft, char id[MESSAGE_ID]) {
    struct hydra_text about = {0}, body = {0}; long long now = (long long)time(NULL);
    if (!new_id(box, draft->sender, now, id)) return NOT_WRITTEN;
    hydra_text_format(&about, "type=%s\ndelivery=%s\nsender=%s\ntarget=%s\ntarget_instance=%s\nqueued_at=%lld\n",
        draft->type, draft->delivery, draft->sender, draft->target, box->instance, now);
    hydra_text_format(&body, "%s\n", draft->text);
    /* The message itself last: it is there only once it is described. */
    if (store(box, "metadata", id, &about) && receipt(box, id, "queued", box->instance) && store(box, "queue", id, &body)) return NULL;
    hydra_text_free(&body);
    return NOT_WRITTEN;
}
const char *message_send(const struct message_draft *draft, char id[MESSAGE_ID]) {
    const char *const types[] = {"note", "request", "steer", "handoff", "cancel", NULL}, *const deliveries[] = {"inbox", "safe-point", NULL};
    struct box box; const char *problem;
    if (!f_listed(types, draft->type)) return "the message type must be note, request, steer, handoff or cancel";
    if (!f_listed(deliveries, draft->delivery)) return "delivery must be inbox or safe-point";
    if (!*draft->target || !*draft->text) return "a target branch and a message are required";
    if (strpbrk(draft->sender, "\r\n")) return "the sender must be one line";
    if ((problem = box_open(&box, draft->target, "message append"))) return problem;
    problem = queue(&box, draft, id);
    box_close(&box);
    return problem;
}

/* The value after "key=" of a record, to free; other when it has none. */
static char *value_of(const char *record, const char *key, const char *other) {
    size_t length = strlen(key);
    for (const char *line = record; line && *line;) {
        size_t size = strcspn(line, "\n");
        if (size > length + 1 && !strncmp(line, key, length) && line[length] == '=') {
            struct hydra_text value = {0};
            hydra_text_format(&value, "%.*s", (int)(size - length - 1), line + length + 1);
            return hydra_text_take(&value);
        }
        line += size + (line[size] == '\n');
    }
    return strdup(other);
}
static void message_free(struct message *message) {
    free(message->sender); free(message->type); free(message->delivery); free(message->instance); free(message->text);
}
/* The sender stands between the first and the last underscore of the name. */
static char *sender_of(const char *id) {
    const char *first = strchr(id, '_'), *last = strrchr(id, '_'); struct hydra_text sender = {0};
    if (!first) first = id; else first++;
    if (last < first) last = id + strlen(id);
    hydra_text_format(&sender, "%.*s", (int)(last - first), first);
    return hydra_text_take(&sender);
}
static bool message_load(const struct box *box, const char *id, struct message *message) {
    char path[F_PATH], *about; size_t length;
    memset(message, 0, sizeof(*message));
    if (f_copy(message->id, sizeof(message->id), id) || !part(box, "queue", id, path) || !(message->text = f_read(path, F_LIMIT))) return false;
    for (length = strlen(message->text); length && message->text[length - 1] == '\n'; length--) message->text[length - 1] = '\0';
    about = part(box, "metadata", id, path) ? f_read(path, 65536) : NULL;
    message->described = about != NULL; message->sent_at = strtoll(id, NULL, 10);
    message->sender = sender_of(id); message->type = value_of(about, "type", "note");
    message->delivery = value_of(about, "delivery", "inbox"); message->instance = value_of(about, "target_instance", "");
    free(about);
    return message->sender && message->type && message->delivery && message->instance;
}

/* What to do with one queued message; NULL to go on with the next. */
typedef const char *(*message_step)(const struct box *box, const struct message *message, void *context);
#define ENOUGH ""
static int only_messages(const struct dirent *entry) { return entry->d_name[0] != '.'; }
static int by_name(const struct dirent **left, const struct dirent **right) { return strcmp((*left)->d_name, (*right)->d_name); }
static const char *visit(const struct box *box, const char *id, message_step step, void *context) {
    char path[F_PATH]; struct stat st; struct message message; const char *problem = "a message cannot be read";
    if (!part(box, "queue", id, path) || lstat(path, &st) || !S_ISREG(st.st_mode)) return NULL;
    if (message_load(box, id, &message)) problem = step(box, &message, context);
    message_free(&message);
    return problem;
}
/* Opens the queue of a branch and takes the step for each message, oldest first. */
static const char *each_message(const char *branch, const char *operation, message_step step, void *context) {
    struct box box; char path[F_PATH]; struct dirent **entries; int count; const char *problem;
    /* A head that never got a message has no queue to lock or create. */
    if (!f_head_of_branch(branch, &box.head)) return NO_HEAD;
    if (!part(&box, "queue", "", path) || f_present(path) == F_MISSING) return NULL;
    if ((problem = box_open(&box, branch, operation))) return problem;
    if (!part(&box, "queue", "", path) || (count = scandir(path, &entries, only_messages, by_name)) < 0) { box_close(&box); return "the message store cannot be read"; }
    for (int i = 0; i < count; i++) {
        if (!problem) problem = visit(&box, entries[i]->d_name, step, context);
        free(entries[i]);
    }
    free(entries); box_close(&box);
    return problem && *problem ? problem : NULL;
}
static bool for_another(const struct box *box, const struct message *message) {
    return *message->instance && strcmp(message->instance, box->instance) != 0;
}
static const char *set_aside(const struct box *box, const struct message *message) {
    return receipt(box, message->id, "stale", message->instance) && to_archive(box, message->id) ? NULL : NOT_WRITTEN;
}

struct receiving { bool peek; message_reader reader; void *context; };
static const char *receive_one(const struct box *box, const struct message *message, void *context) {
    const struct receiving *receiving = context; char path[F_PATH];
    if (for_another(box, message)) return receiving->peek ? NULL : set_aside(box, message);
    if (!receiving->reader(receiving->context, message)) return "the messages could not be printed; the rest stay queued";
    if (receiving->peek) return NULL;
    if (!part(box, "queue", message->id, path) || unlink(path)) return NOT_WRITTEN;
    return !message->described || receipt(box, message->id, "delivered", box->instance) ? NULL : NOT_WRITTEN;
}
const char *message_receive(const char *branch, bool peek, message_reader reader, void *context) {
    struct receiving receiving = {peek, reader, context};
    return each_message(branch, "message receive", receive_one, &receiving);
}

struct draining { const char *instance; size_t left; struct hydra_text *out; };
static const char *drain_one(const struct box *box, const struct message *message, void *context) {
    struct draining *draining = context; size_t size = strlen(message->text) + 1;
    if (strcmp(message->delivery, "safe-point")) return NULL;
    if (strcmp(box->instance, draining->instance)) return "the head runs another instance now";
    if (strcmp(message->instance, draining->instance)) return set_aside(box, message);
    if (size > draining->left) return ENOUGH;
    if (!to_archive(box, message->id) || !receipt(box, message->id, "delivered", draining->instance)) return NOT_WRITTEN;
    hydra_text_format(draining->out, "%s\n", message->text);
    draining->left -= size;
    return NULL;
}
const char *message_safe_point(const char *branch, const char *instance, size_t budget, struct hydra_text *out) {
    struct draining draining = {instance, budget, out}; struct f_head head; char *current; bool same;
    if (!f_head_of_branch(branch, &head)) return NO_HEAD;
    current = f_head_field(&head, "current-instance"); same = current && !strcmp(current, instance);
    free(current);
    return same ? each_message(branch, "deliver safe-point steering", drain_one, &draining) : "the head runs another instance now";
}

static const char *archive_one(const struct box *box, const struct message *message, void *context) {
    (void)context;
    return to_archive(box, message->id) ? NULL : NOT_WRITTEN;
}
const char *message_archive(const char *branch) { return each_message(branch, "archive messages on teardown", archive_one, NULL); }
