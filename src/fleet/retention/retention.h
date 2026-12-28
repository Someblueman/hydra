#ifndef HYDRA_RETENTION_H
#define HYDRA_RETENTION_H
#include "fleet/support/json.h"
#include <sys/types.h>

/* A host keeps a small receipt of every task and run for good. */
#define RT_RECORDS 16384
/* Files of one record, and of all. */
#define RT_FILES 262144
#define RT_INVENTORY_FILES (RT_RECORDS * 256)
struct rt_record {
    char path[F_PATH], id[128], project[128], submission_key[160];
    bool task, protected, expired, selected, done;
    const char *reason;
    int owner; /* its lock while it is read or expired, else -1 */
    int64_t newest, bytes, payload_bytes;
    size_t seen, payload_files, payload_paths; /* how many, and their length together */
    json_object *files, *refs; /* files only while the lock is held */
};
/* A record by one of the names that others refer to it with. */
struct rt_link { const char *name; size_t record; };
struct rt_inventory {
    struct rt_record *records;
    struct rt_link *links; /* sorted by name */
    size_t count, room, files, link_count;
    int64_t now, audit_seconds, max_bytes, max_evidence_records;
};
/* All input objects/paths are borrowed. Returned JSON belongs to the caller. */
json_object *retention_cli(int argc, char **argv);
json_object *retention_state(const char *directory);
bool retention_expired(const char *directory);
int rt_scan(struct rt_inventory *inventory);
/* Reads a scanned record again and keeps its owner lock; it becomes protected
 * when it no longer may be expired. scanned receives its references as they
 * were (caller-owned). */
int rt_reread(const struct rt_inventory *inventory, struct rt_record *record, json_object **scanned);
/* Lets go of the lock and of what was read for the expiry. */
void rt_unlock(struct rt_record *record);
/* Indexes the names and protects what protected records refer to. */
int rt_links_init(struct rt_inventory *inventory);
/* Protects what refs names, and what that refers to in turn. */
int rt_protect(struct rt_inventory *inventory, json_object *refs);
/* The records linked by references, over those that may be expired: head[i] is
 * the first member of the group that begins with record i, next[i] the member
 * after i; inventory->count ends both. The caller frees *head and *next. */
int rt_groups(const struct rt_inventory *inventory, size_t **head, size_t **next);
/* Expires the selected records. changed says that a record found protected only
 * now, or one it refers to, was left alone. */
int rt_apply(struct rt_inventory *inventory, bool *changed);
void rt_release(struct rt_inventory *inventory);
int rt_record_files(struct rt_inventory *inventory, struct rt_record *record);
bool rt_payload(bool task, const char *relative);
int rt_expire(struct rt_inventory *inventory, struct rt_record *record);
int64_t retention_audit_until(const char *directory);
int rt_audit_commit(struct rt_inventory *inventory);
int rt_hash_at(int directory, const char *name, char digest[65]);
int rt_parent(int root, const char *relative, char name[256]);
#endif
