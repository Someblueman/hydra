#include "fleet/retention/retention.h"
#include <stdlib.h>
#include <sys/resource.h>

/* Files that the process needs beside the locks of one group. */
#define OTHER_FILES 32U

/* Whether as many files can be open at once as a group has records; raises
 * the soft limit for the rare group that needs it. */
static bool files_suffice(size_t records) {
    struct rlimit limit; rlim_t wanted = (rlim_t)records + OTHER_FILES;
    if (getrlimit(RLIMIT_NOFILE, &limit)) return false;
    if (limit.rlim_cur == RLIM_INFINITY || limit.rlim_cur >= wanted) return true;
    if (limit.rlim_max != RLIM_INFINITY && limit.rlim_max < wanted) return false;
    limit.rlim_cur = wanted;
    return !setrlimit(RLIMIT_NOFILE, &limit);
}
/* Reads one record again under its lock. One that may no longer be expired
 * protects what it refers to now and what it referred to when it was scanned. */
static int member_check(struct rt_inventory *inventory, struct rt_record *record, bool *changed) {
    json_object *scanned = NULL;
    int status = rt_reread(inventory, record, &scanned);
    if (!status && record->protected) {
        *changed = true;
        status = rt_protect(inventory, scanned) || rt_protect(inventory, record->refs) ? -1 : 0;
    }
    json_object_put(scanned); return status;
}
/* Everything that refers to a record of the group, and may be expired itself,
 * is in the group. With all its locks held none of them can become active, so
 * no active record loses evidence that it refers to. */
static int group_expire(struct rt_inventory *inventory, size_t first, const size_t *next, bool *changed) {
    size_t end = inventory->count, members = 0, i; int status = 0;
    for (i = first; i != end; i = next[i]) members++;
    if (!files_suffice(members)) {
        for (i = first; i != end; i = next[i]) {
            inventory->records[i].protected = true; inventory->records[i].reason = "owner_locked_or_unavailable";
        }
        *changed = true; return 0;
    }
    for (i = first; !status && i != end; i = next[i]) status = member_check(inventory, &inventory->records[i], changed);
    for (i = first; !status && i != end; i = next[i]) {
        struct rt_record *record = &inventory->records[i];
        if (record->protected || !record->selected) continue;
        status = rt_expire(inventory, record); record->done = true;
    }
    for (i = first; i != end; i = next[i]) rt_unlock(&inventory->records[i]);
    return status;
}
static bool group_selected(const struct rt_inventory *inventory, size_t first, const size_t *next) {
    for (size_t i = first; i != inventory->count; i = next[i]) if (inventory->records[i].selected) return true;
    return false;
}
int rt_apply(struct rt_inventory *inventory, bool *changed) {
    size_t *head, *next; int status = 0;
    if (rt_groups(inventory, &head, &next)) return -1;
    for (size_t i = 0; !status && i < inventory->count; i++)
        if (group_selected(inventory, head[i], next)) status = group_expire(inventory, head[i], next, changed);
    free(head); free(next); return status;
}
