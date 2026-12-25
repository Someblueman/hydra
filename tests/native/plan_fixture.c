#include "plan_fixture.h"
char pf_folder[F_PATH], pf_hydra[F_PATH], pf_estimates[F_PATH],
    pf_origin[F_PATH];
static char repo[F_PATH], policy[F_PATH];
json_object *pf_plan;
void pf_setup(void) {
  char tmp[] = "/tmp/hydra-plan-XXXXXX", source[F_PATH], home[F_PATH];
  assert(getcwd(pf_origin, sizeof pf_origin));
  nt_path(pf_hydra, pf_origin, "bin/hydra");
  nt_path(policy, pf_origin, "tests/fixtures/plan/policy.json");
  nt_path(source, pf_origin, "tests/fixtures/plan/plan.json");
  pf_plan = f_read_json(source, 1000000);
  assert(pf_plan);
  assert(mkdtemp(tmp));
  assert(!f_copy(pf_folder, sizeof pf_folder, tmp));
  nt_path(repo, pf_folder, "repo");
  nt_path(source, pf_origin, "tests/fixtures/plan/repo");
  nt_repo(source, repo);
  nt_path(home, pf_folder, "home");
  nt_path(pf_estimates, pf_folder, "estimates.json");
  assert(!setenv("HYDRA_HOME", home, 1));
  if (!getenv("HYDRA_FLEET_BIN")) {
    nt_path(source, pf_origin, "build/hydra-fleet");
    assert(!setenv("HYDRA_FLEET_BIN", source, 1));
  }
  assert(!chdir(repo));
}
void pf_finish(const char *message) {
  json_object_put(pf_plan);
  assert(!chdir(pf_origin));
  nt_finish(pf_folder, message);
}
void pf_range(json_object *row, int low, int high) {
  const char *keys[] = {"milliseconds", "cost_microunits"};
  for (size_t j = 0; j < 2; j++) {
    json_object *a = json_object_new_array();
    json_object_array_add(a, json_object_new_int(low));
    json_object_array_add(a, json_object_new_int(high));
    json_object_object_add(row, keys[j], a);
  }
}
json_object *pf_cli(const char *op, const char *a, const char *b,
                        const char *c, const char *d, int status) {
  char *argv[] = {pf_hydra,     "workflow", "plan",    (char *)op, (char *)a,
                  (char *)b, (char *)c,  (char *)d, NULL};
  struct f_capture r = nt_run(argv);
  json_object *v = nt_output(&r, status);
  f_capture_free(&r);
  return v;
}
json_object *pf_data(json_object *v) {
  json_object *out = nt_clone(f_field(v, "data"));
  json_object_put(v);
  return out;
}
void pf_compile(const char *name, json_object *p, char output[F_PATH],
                    char digest[65]) {
  char source[F_PATH], file[128];
  assert(snprintf(file, sizeof file, "%s.plan.json", name) > 0);
  nt_path(source, pf_folder, file);
  nt_json_write(source, p ? p : pf_plan);
  assert(snprintf(file, sizeof file, "%s.compiled.json", name) > 0);
  nt_path(output, pf_folder, file);
  json_object_put(pf_cli("compile", source, policy, output, NULL, 0));
  json_object *v = pf_cli("show", output, "--json", NULL, NULL, 0);
  assert(!f_copy(digest, 65, f_string(f_field(v, "data"), "sha256")));
  json_object_put(v);
}
static void estimate(const char *id, int low, int high, json_object *plans) {
  json_object *e = f_parse("{\"source\":\"Explicit test "
                           "intervals\",\"cost_unit\":\"USD\",\"steps\":{}}");
  const char *names[] = {"spawn", "compose", "verify"};
  for (size_t i = 0; i < 3; i++) {
    json_object *s = json_object_new_object();
    pf_range(s, low, high);
    json_object_object_add(f_field(e, "steps"), names[i], s);
  }
  json_object_object_add(plans, id, e);
}
void pf_write_estimates(const char *a, int low, int high, const char *b,
                            int blow, int bhigh) {
  json_object *v = f_parse("{\"schema_version\":1,\"plans\":{}}");
  estimate(a, low, high, f_field(v, "plans"));
  if (b)
    estimate(b, blow, bhigh, f_field(v, "plans"));
  nt_json_write(pf_estimates, v);
  json_object_put(v);
}
