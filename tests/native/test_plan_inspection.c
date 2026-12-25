#include "plan_fixture.h"
static bool contains(json_object *array, const char *text) {
  for (size_t i = 0; i < json_object_array_length(array); i++)
    if (!strcmp(json_object_get_string(json_object_array_get_idx(array, i)),
                text))
      return true;
  return false;
}
static json_object *step(json_object *p, size_t i) {
  return json_object_array_get_idx(f_field(p, "steps"), i);
}
int main(void) {
  char left[F_PATH], right[F_PATH], lid[65], rid[65];
  pf_setup();
  pf_compile("base", NULL, left, lid);
  char *git[] = {"git", "status", "--porcelain", NULL};
  struct f_capture before = nt_run(git);
  json_object *v = pf_data(pf_cli("explain", left, NULL, NULL, NULL, 0)),
              *nodes = f_field(v, "nodes");
  assert(!strcmp(f_string(v, "plan_sha256"), lid));
  assert(json_object_array_length(nodes) == 3);
  const char *names[] = {"spawn", "compose", "verify"};
  for (size_t i = 0; i < 3; i++) {
    json_object *n = json_object_array_get_idx(nodes, i);
    assert(!strcmp(f_string(n, "id"), names[i]) &&
           !strcmp(f_string(n, "outcome_link"), "reachable"));
  }
  nt_equal(
      f_field(
          json_object_array_get_idx(
              f_field(json_object_array_get_idx(nodes, 1), "dependencies"), 0),
          "reasons"),
      "[\"creates_execution_head\"]");
  nt_equal(json_object_array_get_idx(
               f_field(json_object_array_get_idx(
                           f_field(json_object_array_get_idx(nodes, 2),
                                   "dependencies"),
                           0),
                       "reasons"),
               0),
           "{\"kind\":\"artifact_input\",\"input\":\"subject\",\"output\":"
           "\"report\"}");
  assert(!f_field(f_field(v, "metrics"), "critical_path_milliseconds") &&
         !f_field(f_field(v, "metrics"), "cost_microunits"));
  nt_equal(f_field(f_field(f_field(v, "metrics"), "hard_budgets"),
                   "timeout_seconds"),
           "180");
  json_object_put(v);
  struct f_capture after = nt_run(git);
  assert(!strcmp(before.out, after.out));
  f_capture_free(&before);
  f_capture_free(&after);
  pf_compile("left", NULL, left, lid);
  json_object *changed = nt_clone(pf_plan);
  json_object_object_add(f_field(step(changed, 1), "args"), "argv",
                         f_parse_value("[\"sh\",\"other-compose.sh\"]"));
  pf_compile("right", changed, right, rid);
  json_object_put(changed);
  pf_write_estimates(lid, 10, 20, rid, 100, 200);
  v = pf_data(pf_cli("compare", left, right, "--estimates", pf_estimates, 0));
  nt_equal(f_field(v, "matched_scope"), "true");
  assert(!strcmp(f_string(v, "modeled_preference"), "left"));
  nt_equal(f_field(f_field(v, "left"), "critical_path_milliseconds"),
           "[30,60]");
  json_object *again =
      pf_data(pf_cli("compare", left, right, "--estimates", pf_estimates, 0));
  assert(json_object_equal(v, again));
  json_object_put(again);
  nt_equal(f_field(json_object_array_get_idx(
                       f_field(f_field(v, "invalidation"), "checks"), 0),
                   "binding_changed"),
           "true");
  assert(
      strstr(f_string(f_field(v, "invalidation"), "reuse_policy"), "no reuse"));
  json_object_put(v);
  v = pf_data(pf_cli("compare", left, right, NULL, NULL, 0));
  assert(!strcmp(f_string(v, "modeled_preference"), "unresolved"));
  json_object_put(v);
  pf_write_estimates(lid, 40000, 50000, rid, 100000, 200000);
  v = pf_data(pf_cli("compare", left, right, "--estimates", pf_estimates, 0));
  nt_equal(f_field(f_field(v, "left"), "estimate_budget_conflict"), "true");
  assert(!strcmp(f_string(v, "modeled_preference"), "unresolved"));
  json_object_put(v);
  changed = nt_clone(pf_plan);
  f_string_add(json_object_array_get_idx(f_field(changed, "requirements"), 0),
               "criterion", "A materially different target");
  pf_compile("scope", changed, right, rid);
  json_object_put(changed);
  v = pf_data(pf_cli("compare", left, right, NULL, NULL, 0));
  nt_equal(f_field(v, "matched_scope"), "false");
  assert(contains(f_field(v, "scope_differences"), "requirements") &&
         !strcmp(f_string(v, "modeled_preference"), "unresolved"));
  json_object_put(v);
  const char *keys[] = {"envelope", "data"};
  for (size_t i = 0; i < 2; i++) {
    changed = nt_clone(pf_plan);
    if (!i)
      json_object_object_add(f_field(changed, "envelope"), "timeout_seconds",
                             json_object_new_int(170));
    else
      json_object_object_add(
          f_field(f_field(f_field(f_field(f_field(changed, "data"), "steps"),
                                  "compose"),
                          "outputs"),
                  "report"),
          "max_bytes", json_object_new_int(1023));
    pf_compile(keys[i], changed, right, rid);
    json_object_put(changed);
    v = pf_data(pf_cli("compare", left, right, NULL, NULL, 0));
    nt_equal(f_field(v, "matched_scope"), "false");
    assert(contains(f_field(v, "scope_differences"), keys[i]));
    json_object_put(v);
  }
  pf_compile("bad-estimate", NULL, left, lid);
  pf_write_estimates(lid, 1, 2, NULL, 0, 0);
  json_object *original = f_read_json(pf_estimates, 1000000);
  const char *ranges[] = {"[-1,2]",  "[2,1]",    "[0,10000000000000]",
                          "[1.5,2]", "[true,2]", "[1]"};
  for (size_t i = 0; i < 8; i++) {
    changed = nt_clone(original);
    json_object *plans = f_field(changed, "plans"),
                *entry = f_field(plans, lid);
    if (i < 6)
      json_object_object_add(f_field(f_field(entry, "steps"), "spawn"),
                             "milliseconds", f_parse_value(ranges[i]));
    else if (i == 6) {
      json_object_object_add(
          plans,
          "0000000000000000000000000000000000000000000000000000000000000000",
          nt_clone(entry));
      json_object_object_del(plans, lid);
    } else
      json_object_object_add(f_field(entry, "steps"), "unknown",
                             json_object_new_object());
    nt_json_write(pf_estimates, changed);
    json_object_put(changed);
    json_object_put(pf_cli("explain", left, "--estimates", pf_estimates, NULL, 1));
  }
  json_object_put(original);
  changed = f_read_json(left, 1000000);
  json_object_object_add(step(f_field(changed, "plan"), 0), "needs",
                         f_parse_value("[\"verify\"]"));
  nt_json_write(left, changed);
  json_object_put(changed);
  json_object_put(pf_cli("explain", left, NULL, NULL, NULL, 1));
  changed = nt_clone(pf_plan);
  json_object_array_add(f_field(step(changed, 2), "needs"),
                        json_object_new_string("spawn"));
  pf_compile("partial", changed, left, lid);
  json_object_put(changed);
  pf_write_estimates(lid, 5, 7, NULL, 0, 0);
  changed = f_read_json(pf_estimates, 1000000);
  json_object_object_del(
      f_field(f_field(f_field(f_field(changed, "plans"), lid), "steps"),
              "compose"),
      "milliseconds");
  nt_json_write(pf_estimates, changed);
  json_object_put(changed);
  v = pf_data(pf_cli("explain", left, "--estimates", pf_estimates, NULL, 0));
  assert(!f_field(f_field(v, "metrics"), "critical_path_milliseconds"));
  nt_equal(f_field(f_field(v, "metrics"), "cost_microunits"), "[15,21]");
  nt_equal(f_field(f_field(v, "metrics"), "edges"), "3");
  json_object_put(v);
  pf_finish("Plan inspection: all six original case groups passed");
  return 0;
}
