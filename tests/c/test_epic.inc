/* Epics: a graph of plans is read exactly, malformed ones are named, and the
 * state of each part follows from the records on disk. */
#include "fleet/plan/epic.h"
#define EPIC_PLAN "{\"plan\":\"simple-1\",\"objective\":\"Do it\",\"steps\":[{\"id\":\"a\",\"agent\":\"x\",\"branch\":\"side\"},{\"id\":\"b\",\"run\":[\"true\"]}],\"done_when\":[{\"criterion\":\"c\",\"check\":\"b\"}]}"
#define EPIC_SAMPLE "{\"epic\":\"epic-1\",\"goal\":\"A Notes app, with search and much more\",\"parts\":[" \
    "{\"id\":\"whole\",\"needs\":[\"ui\",\"search\",\"ui\"],\"plan\":" EPIC_PLAN "},{\"id\":\"ui\",\"plan\":" EPIC_PLAN "},{\"id\":\"search\",\"objective\":\"Find\",\"needs\":[\"ui\"]}]}"
static json_object *epic_part_at(json_object *epic, size_t i) { return json_object_array_get_idx(f_field(epic, "parts"), i); }
/* The sample with one member of the epic (part < 0) or of a part changed. */
static void expect_epic(int part, const char *key, const char *json, const char *code) {
    json_object *draft = f_parse(EPIC_SAMPLE), *errors = json_object_new_array(), *epic;
    bool found = false;
    assert(draft);
    json_object_object_add(part < 0 ? draft : epic_part_at(draft, (size_t)part), key, f_parse_value(json));
    epic = epic_normal(draft, errors);
    for (size_t i = 0; i < json_object_array_length(errors); i++) found |= !strcmp(f_string(json_object_array_get_idx(errors, i), "code"), code);
    if (!found) fprintf(stderr, "%s=%s: %s\n", key, json, json_object_to_json_string(errors));
    assert(!epic && found);
    json_object_put(errors); json_object_put(draft);
}
static void epic_cases(void) {
    json_object *draft = f_parse(EPIC_SAMPLE), *errors = json_object_new_array(), *epic = epic_normal(draft, errors), *plan;
    assert(epic && !strcmp(f_string(epic, "id"), "a-notes-app-with-search"));
    assert(json_object_array_length(f_field(epic_part_at(epic, 0), "needs")) == 2);
    assert(!strcmp(f_string(epic_part_at(epic, 1), "objective"), "Do it"));
    /* Normal already: reading it again changes nothing. */
    plan = epic_normal(epic, errors); assert(plan && json_object_equal(plan, epic)); json_object_put(plan);
    plan = epic_part_plan(epic, "ui", 1);
    assert(plan && !strcmp(f_string(plan, "worker"), "a-notes-app-with-search-ui") && !strcmp(f_string(plan, "id"), "a-notes-app-with-search-ui"));
    assert(!strcmp(f_string(json_object_array_get_idx(f_field(plan, "steps"), 0), "branch"), "side")); json_object_put(plan);
    /* Another attempt keeps the branches of the first. */
    plan = epic_part_plan(epic, "ui", 3);
    assert(plan && !strcmp(f_string(plan, "worker"), "a-notes-app-with-search-ui-3") && !strcmp(f_string(json_object_array_get_idx(f_field(plan, "steps"), 0), "branch"), "side-3")); json_object_put(plan);
    assert(!epic_part_plan(epic, "search", 1) && !epic_part_plan(epic, "nobody", 1));
    json_object_put(epic);
    /* A goal that starts with a digit still gives an ID an epic may have. */
    json_object_object_add(draft, "goal", json_object_new_string("2027 notes and lists app"));
    epic = epic_normal(draft, errors); assert(epic && !strcmp(f_string(epic, "id"), "epic-2027-notes-and-list"));
    json_object_put(epic); json_object_put(errors); json_object_put(draft);

    expect_epic(-1, "epic", "\"epic-2\"", "invalid_epic"); expect_epic(-1, "steps", "[]", "invalid_epic");
    expect_epic(-1, "goal", "\"\"", "invalid_epic"); expect_epic(-1, "goal", "7", "invalid_epic");
    expect_epic(-1, "parts", "[]", "invalid_epic"); expect_epic(-1, "parts", "{}", "invalid_epic"); expect_epic(-1, "parts", "[7]", "invalid_part");
    expect_epic(-1, "id", "\"Not An ID\"", "invalid_epic"); expect_epic(-1, "id", "\"a-name-of-more-than-24-chars\"", "invalid_epic");
    expect_epic(1, "id", "\"search\"", "duplicate_part"); expect_epic(1, "id", "\"../up\"", "invalid_part"); expect_epic(1, "id", "7", "invalid_part");
    expect_epic(1, "needs", "[\"nobody\"]", "missing_dependency"); expect_epic(1, "needs", "[\"ui\"]", "dependency_cycle");
    expect_epic(1, "needs", "[\"whole\"]", "dependency_cycle"); expect_epic(1, "needs", "\"search\"", "invalid_part"); expect_epic(1, "needs", "[7]", "invalid_part");
    expect_epic(1, "worker", "\"mine\"", "invalid_part"); expect_epic(1, "plan", "{\"schema_version\":1}", "invalid_part");
    expect_epic(1, "plan", "{\"plan\":\"simple-1\",\"objective\":\"x\",\"worker\":\"mine\"}", "invalid_part");
    expect_epic(2, "objective", "null", "invalid_part"); expect_epic(2, "objective", "\"\"", "invalid_part");
}

static void epic_file(const char *root, const char *name, const char *text) {
    char path[F_PATH], *slash;
    FILE *out;
    assert(!f_path(path, sizeof(path), root, name) && (slash = strrchr(path, '/')));
    *slash = '\0'; assert(!f_mkdirs(path)); *slash = '/';
    assert((out = fopen(path, "w")) && fputs(text, out) >= 0 && !fclose(out));
}
static void expect_state(const char *root, size_t part, enum epic_state state) {
    struct epic epic;
    assert(epic_load(&epic, root, "e", "draft.json", root));
    if (epic.part[part].state != state) fprintf(stderr, "%s is %s\n", epic.part[part].id, epic_state_name(epic.part[part].state));
    assert(epic.part[part].state == state);
    epic_free(&epic);
}
/* Parts: 0 whole needs ui and search, 1 ui carries a plan, 2 search needs ui. */
static void epic_state_cases(const char *base) {
    json_object *source = f_parse(EPIC_SAMPLE), *errors = json_object_new_array(), *draft = epic_normal(source, errors);
    char root[F_PATH], launch[F_PATH], missing[EPIC_TEXT];
    struct epic epic;
    assert(!f_path(root, sizeof(root), base, "epic-project") && !f_path(launch, sizeof(launch), root, "epics/e/parts/ui/launch"));
    json_object_object_add(draft, "id", json_object_new_string("e"));
    epic_file(root, "epics/e/draft.json", json_object_to_json_string(draft));
    expect_state(root, 0, EPIC_WAITING); expect_state(root, 1, EPIC_READY); expect_state(root, 2, EPIC_WAITING);
    assert(epic_load(&epic, root, "e", "draft.json", root) && epic.order[0] == 1 && !epic.done);
    epic_missing(&epic, 0, missing, sizeof(missing)); assert(!strcmp(missing, "ui,search")); epic_free(&epic);
    epic_file(root, "epics/e/parts/ui/launch", "d1\n"); expect_state(root, 1, EPIC_RUNNING);
    epic_file(root, "workflows/launches/d1/state", "failed\n"); expect_state(root, 1, EPIC_FAILED);
    /* The run of an earlier launch does not hide a later one. */
    epic_file(root, "workflows/runs/run_1/epic", "e\tui\n"); epic_file(root, "workflows/runs/run_1/created-at", "10\n");
    epic_file(root, "workflows/runs/run_1/plan-accepted", "d1\n"); epic_file(root, "workflows/runs/run_1/state", "running\n");
    expect_state(root, 1, EPIC_RUNNING);
    epic_file(root, "workflows/runs/run_1/steps/ask/state", "waiting-approval\n"); expect_state(root, 1, EPIC_ASKING);
    epic_file(root, "workflows/runs/run_1/state", "failed\n"); expect_state(root, 1, EPIC_FAILED);
    epic_file(root, "epics/e/parts/ui/launch", "d2\n"); expect_state(root, 1, EPIC_RUNNING);
    epic_file(root, "epics/e/parts/ui/launch", "d1\n"); epic_file(root, "epics/e/parts/ui/retried", "run_1\n"); expect_state(root, 1, EPIC_FAILED);
    assert(!remove(launch)); expect_state(root, 1, EPIC_READY);
    /* A run of another epic is not this one's. */
    epic_file(root, "workflows/runs/run_2/epic", "f\tui\n"); epic_file(root, "workflows/runs/run_2/state", "running\n"); expect_state(root, 1, EPIC_READY);
    epic_file(root, "workflows/runs/run_3/epic", "e\tui\n"); epic_file(root, "workflows/runs/run_3/created-at", "11\n");
    epic_file(root, "workflows/runs/run_3/state", "succeeded\n"); expect_state(root, 1, EPIC_MERGING);
    epic_file(root, "epics/e/parts/ui/problem", "conflict\n"); expect_state(root, 1, EPIC_CONFLICT);
    epic_file(root, "epics/e/parts/ui/done", "1\n"); expect_state(root, 1, EPIC_DONE); expect_state(root, 2, EPIC_READY);
    /* A part without a plan: its head, then the plan that head publishes. */
    epic_file(root, "epics/e/parts/search/head", "h\n"); epic_file(root, "heads/h/desired-state", "running\n"); epic_file(root, "heads/h/branch", "b\n");
    expect_state(root, 2, EPIC_PLANNING);
    epic_file(root, "heads/h/desired-state", "stopped\n"); expect_state(root, 2, EPIC_STOPPED);
    epic_file(root, "heads/h/planning/draft.json", "{}"); expect_state(root, 2, EPIC_PROPOSED);
    assert(!epic_load(&epic, root, "../e", "draft.json", root)); epic_free(&epic);
    json_object_put(draft); json_object_put(errors); json_object_put(source);
}
