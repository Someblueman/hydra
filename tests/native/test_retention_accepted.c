#include "accepted_fixture.h"
#include <dirent.h>
static char base[F_PATH], source[F_PATH], hydra[F_PATH];
static json_object *call(char *const args[], bool ok, json_object *request) {
  struct f_capture c = {0};
  const char *input =
      request ? json_object_to_json_string_ext(request, JSON_C_TO_STRING_PLAIN)
              : NULL;
  assert(!f_run(args, input, input ? strlen(input) : 0, 90, &c));
  assert(!c.timeout);
  if ((c.status == 0) != ok)
    fprintf(stderr, "%s\n%s", c.out, c.err);
  assert((c.status == 0) == ok);
  json_object *v = f_parse(c.out);
  assert(v);
  f_capture_free(&c);
  return v;
}
static json_object *result(const char *id, bool ok) {
  char *args[] = {hydra, "workflow", "plan", "result", (char *)id, NULL};
  return call(args, ok, NULL);
}
static void inventory(json_object *files, const char *dir) {
  DIR *d = opendir(dir);
  struct dirent *e;
  assert(d);
  while ((e = readdir(d))) {
    char p[F_PATH], digest[65];
    struct stat st;
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") ||
        !strcmp(e->d_name, ".git"))
      continue;
    nt_path(p, dir, e->d_name);
    assert(!lstat(p, &st));
    if (S_ISDIR(st.st_mode))
      inventory(files, p);
    else if (S_ISREG(st.st_mode)) {
      assert(!f_hash(p, digest));
      json_object *v = json_object_new_object();
      f_string_add(v, "sha256", digest);
      json_object_object_add(v, "bytes", json_object_new_int64(st.st_size));
      json_object_object_add(files, p, v);
    }
  }
  assert(!closedir(d));
}
static void all_action(json_object *v, const char *action) {
  json_object *records = f_field(f_field(v, "data"), "records");
  assert(json_object_array_length(records));
  for (size_t i = 0; i < json_object_array_length(records); i++)
    assert(!strcmp(f_string(json_object_array_get_idx(records, i), "action"),
                   action));
  json_object_put(v);
}
/* Options: --fleet BIN, --work DIR (copy location). */
enum { OPT_FLEET, OPT_WORK, OPT_COUNT };
static void options(int argc, char **argv, const char *values[OPT_COUNT]) {
  for (int i = 2; i < argc; i += 2) {
    assert(i + 1 < argc);
    int k = !strcmp(argv[i], "--fleet") ? OPT_FLEET : OPT_WORK;
    assert(k != OPT_WORK || !strcmp(argv[i], "--work"));
    values[k] = argv[i + 1];
  }
}
static void resolve(char out[F_PATH], const char *root, const char *arg,
                    const char *fallback) {
  if (!arg)
    arg = fallback;
  if (arg[0] == '/')
    assert(!f_copy(out, F_PATH, arg));
  else
    nt_path(out, root, arg);
}
int main(int argc, char **argv) {
  char root[F_PATH], fixture[F_PATH], original_home[F_PATH], home[F_PATH],
      run[F_PATH], policy[F_PATH], fleet[F_PATH],
      parent[F_PATH], tmp[F_PATH];
  const char *values[OPT_COUNT] = {NULL, NULL};
  assert(argc >= 2);
  assert(getcwd(root, sizeof root));
  nt_path(hydra, root, "bin/hydra");
  resolve(fixture, root, argv[1], NULL);
  options(argc, argv, values);
  resolve(fleet, root, values[OPT_FLEET], "build/hydra-fleet");
  nt_path(source, fixture, "source");
  nt_path(original_home, fixture, "home");
  /* Automated runs keep the mutated copy inside their own fixture. */
  resolve(parent, root, values[OPT_WORK], "build/qualification");
  assert(!f_mkdirs(parent));
  nt_path(tmp, parent, "retention-accepted-native-XXXXXX");
  assert(mkdtemp(tmp));
  assert(!f_copy(base, sizeof base, tmp));
  nt_path(home, base, "home");
  nt_copy_tree(original_home, home);
  af_run_path(run, home);
  af_environment(run, home, fleet);
  assert(!chdir(source));
  json_object *accepted = result(nt_base(run), true);
  assert(!strcmp(f_string(f_field(accepted, "data"), "verdict"), "pass"));
  glob_t tasks;
  af_glob(&tasks, home, "fleet/tasks/task_*");
  assert(tasks.gl_pathc >= 2);
  json_object *bindings = json_object_new_object(),
              *packages = json_object_new_object(),
              *workspaces = json_object_new_object();
  for (size_t i = 0; i < tasks.gl_pathc; i++) {
    char p[F_PATH], workspace[F_PATH];
    const char *t = tasks.gl_pathv[i];
    nt_path(p, t, "acceptance.json");
    char *binding = f_read(p, 8000000);
    assert(binding);
    f_string_add(bindings, nt_base(t), binding);
    free(binding);
    nt_path(p, t, "package.json");
    json_object *package = f_read_json(p, 8000000);
    assert(package);
    json_object_object_add(packages, nt_base(t), package);
    nt_path(workspace, t, "workspace");
    nt_path(p, workspace, "retention-user-change.txt");
    nt_write(p, "preserve this uncommitted workspace file\n");
    inventory(workspaces, workspace);
  }
  assert(json_object_object_length(workspaces) > 0);
  nt_path(policy, base, "policy.json");
  nt_write(policy, "{\"schema_version\":1,\"audit_days\":1,\"max_bytes\":"
                   "67108864,\"max_evidence_records\":1024}");
  nt_old(home);
  char *pin[] = {
      hydra, "fleet", "retention", "pin", "run", (char *)nt_base(run), NULL};
  json_object_put(call(pin, true, NULL));
  char *apply[] = {hydra,      "fleet", "retention", "apply",
                   "--policy", policy,  NULL};
  all_action(call(apply, true, NULL), "preserve");
  json_object *v = result(nt_base(run), true);
  assert(!strcmp(f_string(f_field(v, "data"), "verdict"), "pass"));
  json_object_put(v);
  pin[3] = "unpin";
  json_object_put(call(pin, true, NULL));
  all_action(call(apply, true, NULL), "expire");
  json_object *refused = result(nt_base(run), false);
  assert(
      !strcmp(f_string(f_field(refused, "error"), "code"), "evidence_expired"));
  char *status[] = {hydra,    "workflow", "status", (char *)nt_base(run),
                    "--json", NULL};
  v = call(status, true, NULL);
  assert(!strcmp(f_string(f_field(v, "data"), "state"), "succeeded"));
  nt_equal(f_field(f_field(v, "data"), "evidence_expired"), "true");
  json_object_put(v);
  char *serve[] = {fleet, "fleet", "serve", NULL};
  for (size_t i = 0; i < tasks.gl_pathc; i++) {
    const char *t = tasks.gl_pathv[i], *id = nt_base(t),
               *binding = f_string(bindings, id);
    json_object
        *b = f_parse(binding),
        *r = f_parse(
            "{\"protocol\":1,\"action\":\"task\",\"operation\":\"submit\"}");
    f_string_add(r, "submission_key", f_string(b, "submission_key"));
    json_object_object_add(r, "package", nt_clone(f_field(packages, id)));
    v = call(serve, true, r);
    assert(!strcmp(f_string(f_field(v, "data"), "task_id"), id));
    assert(!strcmp(
        f_string(f_field(f_field(v, "data"), "runtime"), "result_state"),
        "expired"));
    char p[F_PATH];
    nt_path(p, t, "acceptance.json");
    char *after = f_read(p, 8000000);
    assert(after && !strcmp(after, binding));
    free(after);
    nt_path(p, t, "result.json");
    assert(access(p, F_OK));
    json_object_put(v);
    json_object_put(r);
    json_object_put(b);
  }
  json_object
      *b = f_parse(f_string(bindings, nt_base(tasks.gl_pathv[0]))),
      *request = f_parse(
          "{\"protocol\":1,\"action\":\"task\",\"operation\":\"submit\"}");
  f_string_add(request, "submission_key", f_string(b, "submission_key"));
  json_object_object_add(
      request, "package",
      nt_clone(f_field(packages, nt_base(tasks.gl_pathv[1]))));
  v = call(serve, false, request);
  assert(!strcmp(f_string(f_field(v, "error"), "code"), "submission_conflict"));
  json_object_put(v);
  json_object_put(b);
  json_object_put(request);
  glob_t after;
  af_glob(&after, home, "fleet/tasks/task_*");
  assert(after.gl_pathc == tasks.gl_pathc);
  for (size_t i = 0; i < tasks.gl_pathc; i++)
    assert(!strcmp(tasks.gl_pathv[i], after.gl_pathv[i]));
  globfree(&after);
  json_object_object_foreach(workspaces, workspace_path, saved) {
    char digest[65];
    struct stat st;
    assert(!stat(workspace_path, &st) && !f_hash(workspace_path, digest));
    assert(st.st_size == json_object_get_int64(f_field(saved, "bytes")) &&
           !strcmp(digest, f_string(saved, "sha256")));
  }
  json_object_put(call(apply, true, NULL));
  json_object_put(accepted);
  json_object_put(refused);
  json_object_put(bindings);
  json_object_put(packages);
  json_object_put(workspaces);
  globfree(&tasks);
  assert(!chdir(root));
  return 0;
}
