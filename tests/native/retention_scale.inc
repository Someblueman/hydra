/* Many records and few open files, and records that change after the scan. */
#include "fleet/retention/retention.h"
#include <sys/resource.h>
#include <sys/wait.h>
#define FEW_FILES 64
#define MANY 100
static void open_files(rlim_t soft, rlim_t hard) {
  struct rlimit limit;
  assert(!getrlimit(RLIMIT_NOFILE, &limit));
  limit.rlim_cur = soft;
  if (hard)
    limit.rlim_max = hard;
  assert(!setrlimit(RLIMIT_NOFILE, &limit));
}
static rlim_t open_files_now(void) {
  struct rlimit limit;
  assert(!getrlimit(RLIMIT_NOFILE, &limit));
  return limit.rlim_cur;
}
static int actions(json_object *v, const char *name) {
  json_object *a = f_field(f_field(v, "data"), "records");
  int count = 0;
  for (size_t i = 0; i < json_object_array_length(a); i++)
    if (!strcmp(f_string(json_object_array_get_idx(a, i), "action"), name))
      count++;
  return count;
}
/* An inventory needs no open file per record. */
static void many_records(void) {
  char t[MANY][F_PATH], r[F_PATH], key[32];
  rlim_t before = open_files_now();
  for (int i = 0; i < MANY; i++) {
    assert(snprintf(key, sizeof key, "many-%d", i) > 0);
    task(t[i], key, "succeeded");
  }
  run_record(r, "run_active", "running", nt_base(t[7]), NULL);
  open_files(FEW_FILES, 0);
  json_object *v = action("preview", true);
  assert(actions(v, "expire") == MANY - 1 && actions(v, "preserve") == 2);
  json_object_put(v);
  v = action("apply", true);
  open_files(before, 0);
  assert(actions(v, "expire") == MANY - 1 && actions(v, "preserve") == 2);
  json_object_put(v);
  for (int i = 0; i < MANY; i++)
    assert(exists(t[i], "result.json") == (i == 7));
  /* A record that cannot be read still stops everything. */
  char u[F_PATH], p[F_PATH];
  task(u, "late", "succeeded");
  nt_path(p, t[3], "stdout");
  assert(!symlink("elsewhere", p));
  nt_error(action("apply", false), "incomplete_inventory");
  assert(exists(u, "result.json"));
}
/* Linked records are locked together: with more of them than files can be
 * open, they are preserved and the others expire. */
static void linked_records(void) {
  char t[F_PATH], alone[F_PATH], r[F_PATH], id[32];
  int status;
  task(t, "shared", "succeeded");
  task(alone, "alone", "succeeded");
  for (int i = 0; i < MANY - 2; i++) {
    assert(snprintf(id, sizeof id, "run_linked_%d", i) > 0);
    run_record(r, id, "succeeded", nt_base(t), NULL);
  }
  fflush(stdout);
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    open_files(FEW_FILES, FEW_FILES);
    json_object *v = action("apply", true);
    assert(actions(v, "expire") == 1 && actions(v, "preserve") == MANY - 1);
    json_object_put(v);
    _exit(0);
  }
  assert(waitpid(child, &status, 0) == child && !status);
  assert(!exists(alone, "result.json") && exists(t, "result.json"));
  rlim_t before = open_files_now();
  open_files(FEW_FILES, 0);
  apply();
  open_files(before, 0);
  assert(!exists(t, "result.json") && !exists(r, "compiled.json"));
}
static struct rt_record *scanned(struct rt_inventory *inventory, const char *path) {
  for (size_t i = 0; i < inventory->count; i++)
    if (!strcmp(inventory->records[i].id, nt_base(path)))
      return &inventory->records[i];
  assert(0);
  return NULL;
}
static void scan(struct rt_inventory *inventory) {
  memset(inventory, 0, sizeof *inventory);
  inventory->now = (int64_t)time(NULL);
  inventory->audit_seconds = 86400;
  f_home = home;
  assert(!rt_scan(inventory));
  for (size_t i = 0; i < inventory->count; i++) {
    assert(inventory->records[i].owner == -1);
    inventory->records[i].selected = !inventory->records[i].protected;
  }
}
/* A run that starts again between the scan and its expiry keeps its evidence
 * and that of the tasks it names, then or now. */
static void changed_since_scan(void) {
  char t[F_PATH], u[F_PATH], w[F_PATH], r[F_PATH];
  struct rt_inventory inventory;
  bool changed = false;
  task(t, "named", "succeeded");
  task(u, "alone", "succeeded");
  task(w, "named-later", "succeeded");
  run_record(r, "run_again", "failed", nt_base(t), NULL);
  scan(&inventory);
  assert(!scanned(&inventory, r)->protected && !scanned(&inventory, t)->protected);
  nt_write_at(r, "state", "running");
  json_object *v = json_object_new_object();
  f_string_add(v, "task_id", nt_base(w));
  nt_json_at(r, "steps/work/attempt-1/remote/receipt.json", v);
  json_object_put(v);
  /* w was not linked to the run when it was scanned: keep it from going first. */
  scanned(&inventory, w)->selected = false;
  assert(!rt_apply(&inventory, &changed) && changed);
  assert(exists(t, "result.json") && exists(r, "compiled.json") && !exists(u, "result.json"));
  assert(!strcmp(scanned(&inventory, t)->reason, "referenced_evidence"));
  assert(!strcmp(scanned(&inventory, w)->reason, "referenced_evidence"));
  rt_release(&inventory);
}
/* So does a task whose owner took its lock in the meantime. */
static void locked_since_scan(void) {
  char t[F_PATH], r[F_PATH], p[F_PATH];
  struct rt_inventory inventory;
  bool changed = false;
  task(t, "named", "succeeded");
  run_record(r, "run_outer", "succeeded", nt_base(t), NULL);
  scan(&inventory);
  nt_path(p, t, "owner.lock");
  int owner = open(p, O_CREAT | O_WRONLY, 0600);
  assert(owner >= 0 && !flock(owner, LOCK_EX | LOCK_NB));
  assert(!rt_apply(&inventory, &changed) && changed);
  assert(exists(t, "result.json") && !exists(r, "compiled.json"));
  assert(!strcmp(scanned(&inventory, t)->reason, "owner_locked_or_unavailable"));
  assert(!close(owner));
  rt_release(&inventory);
}
