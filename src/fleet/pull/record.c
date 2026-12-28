#define _XOPEN_SOURCE 700
#include "fleet/pull/pull.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

const char *const pull_groups[] = {"checks", "review", "outside", NULL};

/* --- reading --- */

static size_t split(char *line, char *fields[8]) {
    size_t count = 0;
    for (size_t i = 0; i < 8; i++) fields[i] = line + strlen(line);
    while (line && count < 8) { fields[count++] = line; if ((line = strchr(line, '\t'))) *line++ = '\0'; }
    return count;
}
static void read_line(struct pull_record *record, char *line) {
    char *f[8]; (void)split(line, f);
    if (!strcmp(f[0], "PR")) { record->number = f[1]; record->state = f[2]; record->draft = f[3]; record->commit = f[4]; record->review = f[5]; record->url = f[6]; }
    else if (!strcmp(f[0], "CHECKS")) for (size_t i = 0; i < 4; i++) record->checks[i] = f[i + 1];
    else if (!strcmp(f[0], "ITEM")) { for (size_t i = 0; i < PULL_PARTS; i++) record->items[record->count].part[i] = f[i + 1]; record->count++; }
    else if (!strcmp(f[0], "END")) record->read_at = f[1];
}
static bool digits(const char *text) { return *text && strspn(text, "0123456789") == strlen(text); }
bool pull_parse(struct pull_record *record, char *rows) {
    size_t lines = 1; char *next;
    *record = (struct pull_record){.bytes = rows, .number = "", .state = "", .draft = "", .commit = "", .review = "", .url = "", .read_at = "", .checks = {"0", "0", "0", "0"}};
    if (!rows) return false;
    for (const char *at = rows; (at = strchr(at, '\n')); at++) lines++;
    if (!(record->items = calloc(lines, sizeof(*record->items)))) return false;
    for (char *line = rows; *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = '\0';
        read_line(record, line);
    }
    return digits(record->number);
}
static bool place(const struct f_head *head, const char *name, char path[F_PATH]) { return !f_format(path, F_PATH, "%s/pull-request/%s", head->directory, name); }
bool pull_load(struct pull_record *record, const struct f_head *head) {
    char path[F_PATH];
    return pull_parse(record, place(head, "status", path) && f_present(path) == F_FOUND ? f_read(path, F_LIMIT) : NULL);
}
void pull_free(struct pull_record *record) {
    free(record->items); free(record->bytes);
    *record = (struct pull_record){0};
}

/* --- what is new --- */

static bool in_group(const struct pull_item *item, const char *group) { return !strcmp(item->part[PULL_GROUP], group); }
bool pull_is_new(const struct pull_item *item, const char *group) { return in_group(item, group) && !strcmp(item->part[PULL_MARK], "new"); }
struct pull_tally pull_count(const struct pull_record *record, const char *group) {
    struct pull_tally tally = {0}; struct f_sha256 sum; char digest[65];
    f_sha256_init(&sum);
    for (size_t i = 0; i < record->count; i++) {
        const struct pull_item *item = &record->items[i];
        tally.all += in_group(item, group);
        if (!pull_is_new(item, group)) continue;
        for (size_t p = 0; p < PULL_PARTS; p++) f_sha256_update(&sum, item->part[p], strlen(item->part[p]) + 1);
        tally.fresh++;
    }
    f_sha256_final(&sum, digest);
    digest[16] = '\0';
    if (f_copy(tally.revision, sizeof(tally.revision), digest)) *tally.revision = '\0';
    return tally;
}

/* --- writing --- */

static char *rows_of(const struct pull_record *r, long long read_at) {
    struct hydra_text text = {0};
    hydra_text_format(&text, "HYDRA_PR\t1\nPR\t%s\t%s\t%s\t%s\t%s\t%s\n", r->number, r->state, r->draft, r->commit, r->review, r->url);
    hydra_text_format(&text, "CHECKS\t%s\t%s\t%s\t%s\n", r->checks[0], r->checks[1], r->checks[2], r->checks[3]);
    for (size_t i = 0; i < r->count; i++) {
        hydra_text_add(&text, "ITEM");
        for (size_t p = 0; p < PULL_PARTS; p++) hydra_text_format(&text, "\t%s", r->items[i].part[p]);
        hydra_text_add(&text, "\n");
    }
    for (size_t g = 0; pull_groups[g]; g++) {
        struct pull_tally tally = pull_count(r, pull_groups[g]);
        if (tally.all) hydra_text_format(&text, "GROUP\t%s\t%s\t%zu\t%zu\n", pull_groups[g], tally.revision, tally.fresh, tally.all);
    }
    hydra_text_format(&text, "END\t%lld\n", read_at);
    return hydra_text_take(&text);
}
static bool put(const struct pull_record *record, const struct f_head *head, long long read_at) {
    char path[F_PATH], *rows = rows_of(record, read_at); bool done = rows && place(head, "status", path) && !f_write(path, rows, strlen(rows), true);
    free(rows);
    return done;
}
static bool lock(const struct f_head *head, char name[96]) {
    if (!f_format(name, 96, "pull_request_%s", head->id) && f_lock(name, "record pull request")) return true;
    fputs("Error: the pull request record is in use; try again\n", stderr);
    return false;
}
static const struct pull_item *same(const struct pull_record *record, const struct pull_item *item) {
    for (size_t i = 0; i < record->count; i++) if (!strcmp(record->items[i].part[PULL_KEY], item->part[PULL_KEY])) return &record->items[i];
    return NULL;
}
bool pull_save(struct pull_record *answer, const struct f_head *head) {
    struct pull_record old; char name[96]; bool done;
    if (!f_record_make(head->directory, "pull-request") || !lock(head, name)) return false;
    if (pull_load(&old, head)) for (size_t i = 0; i < answer->count; i++) {
        const struct pull_item *before = same(&old, &answer->items[i]);
        if (before) answer->items[i].part[PULL_MARK] = before->part[PULL_MARK];
    }
    done = put(answer, head, (long long)time(NULL));
    f_unlock(name); pull_free(&old);
    return done;
}
/* Whether the item is one of those that the marking is about. */
static bool covered(const struct pull_record *seen, const struct pull_item *item, const struct pull_marking *marking) {
    size_t number = 0; bool all = !strcmp(marking->mark, "new");
    for (size_t i = 0; i < seen->count; i++) {
        const struct pull_item *one = &seen->items[i];
        if (!(all ? in_group(one, marking->group) : pull_is_new(one, marking->group)) || number++ >= marking->first) continue;
        if (!strcmp(one->part[PULL_KEY], item->part[PULL_KEY])) return true;
    }
    return false;
}
bool pull_mark(const struct pull_record *seen, const struct f_head *head, const struct pull_marking *marking) {
    struct pull_record now; char name[96]; bool done;
    if (!lock(head, name)) return false;
    if ((done = pull_load(&now, head))) {
        for (size_t i = 0; i < now.count; i++) if (covered(seen, &now.items[i], marking)) now.items[i].part[PULL_MARK] = marking->mark;
        done = put(&now, head, strtoll(now.read_at, NULL, 10));
    }
    f_unlock(name); pull_free(&now);
    return done;
}
