/* Epics: a graph of plans is read exactly, malformed ones are named, and the
 * state of each part follows from the records on disk. */
#include "fleet/plan/epic.h"
#include "hydra_text.h"
#include <time.h>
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
    /* The goal's own criteria: each a name, what has to hold and a command. */
    expect_epic(-1, "done_when", "[]", "invalid_criterion"); expect_epic(-1, "done_when", "{}", "invalid_criterion");
    expect_epic(-1, "done_when", "[{\"id\":\"a\",\"criterion\":\"x\"}]", "invalid_criterion");
    expect_epic(-1, "done_when", "[{\"id\":\"a\",\"criterion\":\"x\",\"run\":\"make\"}]", "invalid_criterion");
    expect_epic(-1, "done_when", "[{\"id\":\"a\",\"criterion\":\"x\",\"run\":[\"\"]}]", "invalid_criterion");
    expect_epic(-1, "done_when", "[{\"id\":\"a\",\"criterion\":\"x\",\"run\":[\"make\",7]}]", "invalid_criterion");
    expect_epic(-1, "done_when", "[{\"id\":\"A b\",\"criterion\":\"x\",\"run\":[\"make\"]}]", "invalid_criterion");
    expect_epic(-1, "done_when", "[{\"criterion\":\"x\",\"run\":[\"make\"]}]", "invalid_criterion");
    expect_epic(-1, "done_when", "[{\"id\":\"a\",\"criterion\":\"\",\"run\":[\"make\"]}]", "invalid_criterion");
    expect_epic(-1, "done_when", "[{\"id\":\"a\",\"criterion\":\"x\",\"run\":[\"make\"],\"timeout\":0}]", "invalid_criterion");
    expect_epic(-1, "done_when", "[{\"id\":\"a\",\"criterion\":\"x\",\"run\":[\"make\"],\"check\":\"b\"}]", "invalid_criterion");
    expect_epic(-1, "done_when", "[{\"id\":\"a\",\"criterion\":\"x\",\"run\":[\"make\"]},{\"id\":\"a\",\"criterion\":\"y\",\"run\":[\"make\"]}]", "invalid_criterion");
}
/* A part with "each" stands for one part for every item. */
static void epic_each_many(void) {
    struct hydra_text text = {0};
    json_object *errors = json_object_new_array(), *draft, *epic;
    char *made;
    /* 21 parts of three copies each are 63 parts, and one more is too many. */
    hydra_text_add(&text, "{\"epic\":\"epic-1\",\"id\":\"many\",\"goal\":\"g\",\"parts\":[");
    for (int i = 0; i < 21; i++) hydra_text_format(&text, "%s{\"id\":\"p%d\",\"each\":[\"a\",\"b\",\"c\"],\"objective\":\"o\"}", i ? "," : "", i);
    made = hydra_text_take(&text);
    assert(made);
    hydra_text_format(&text, "%s]}", made);
    draft = f_parse(text.bytes); epic = epic_normal(draft, errors);
    assert(epic && json_object_array_length(f_field(epic, "parts")) == 63);
    json_object_put(epic); json_object_put(draft); hydra_text_free(&text);
    hydra_text_format(&text, "%s,{\"id\":\"last\",\"objective\":\"o\"}]}", made);
    draft = f_parse(text.bytes);
    assert(!epic_normal(draft, errors) && json_object_array_length(errors));
    json_object_put(draft); json_object_put(errors); hydra_text_free(&text); free(made);
}
static void epic_each_cases(void) {
    json_object *errors = json_object_new_array(), *epic, *parts, *again, *draft = f_parse(
        "{\"epic\":\"epic-1\",\"id\":\"ports\",\"goal\":\"Port it\",\"parts\":["
        "{\"id\":\"base\",\"objective\":\"Base\"},"
        "{\"id\":\"prep\",\"each\":[\"auth\",{\"id\":\"pay\",\"value\":\"src/billing\"}],\"needs\":[\"base\"],\"objective\":\"Prepare {each}\"},"
        "{\"id\":\"port\",\"each\":[\"auth\",{\"id\":\"pay\",\"value\":\"src/billing\"}],\"needs\":[\"prep-{each}\"],"
        "\"plan\":{\"plan\":\"simple-1\",\"objective\":\"Port {each}\",\"steps\":[{\"id\":\"a\",\"agent\":\"port {each} now\"},{\"id\":\"c\",\"run\":[\"make\",\"check\"]}],\"done_when\":[{\"criterion\":\"ok\",\"check\":\"c\"}]}},"
        "{\"id\":\"whole\",\"needs\":[\"port\",\"base\"],\"objective\":\"All\"}]}");
    assert((epic = epic_normal(draft, errors)) && (parts = f_field(epic, "parts")) && json_object_array_length(parts) == 6);
    assert(!strcmp(f_string(json_object_array_get_idx(parts, 1), "id"), "prep-auth") && !strcmp(f_string(json_object_array_get_idx(parts, 2), "objective"), "Prepare src/billing"));
    /* A copy needs the copy for the same item, and the plan names the value. */
    assert(!strcmp(json_object_to_json_string_ext(f_field(json_object_array_get_idx(parts, 4), "needs"), JSON_C_TO_STRING_PLAIN), "[\"prep-pay\"]"));
    assert(strstr(json_object_to_json_string(f_field(json_object_array_get_idx(parts, 4), "plan")), "port src\\/billing now"));
    /* What needs the part needs every copy. */
    assert(!strcmp(json_object_to_json_string_ext(f_field(json_object_array_get_idx(parts, 5), "needs"), JSON_C_TO_STRING_PLAIN), "[\"port-auth\",\"port-pay\",\"base\"]"));
    again = epic_normal(epic, errors); assert(again && json_object_equal(again, epic));
    json_object_put(again); json_object_put(epic); json_object_put(draft); json_object_put(errors);
    /* Two parts with each under one name are refused, also when their copies differ. */
    draft = f_parse("{\"epic\":\"epic-1\",\"id\":\"twice\",\"goal\":\"g\",\"parts\":[{\"id\":\"prep\",\"each\":[\"a\"],\"objective\":\"A\"},"
                    "{\"id\":\"prep\",\"each\":[\"b\"],\"objective\":\"B\"},{\"id\":\"after\",\"needs\":[\"prep\"],\"objective\":\"C\"}]}");
    errors = json_object_new_array();
    assert(draft && !epic_normal(draft, errors) && strstr(json_object_to_json_string(errors), "duplicate_part"));
    json_object_put(draft); json_object_put(errors);
    expect_epic(0, "each", "[]", "invalid_part");
    expect_epic(0, "each", "[\"Not An Id\"]", "invalid_part");
    expect_epic(0, "each", "[{\"id\":\"a\"}]", "invalid_part");
    epic_each_many();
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

#define EPIC_CRITERIA_SAMPLE "[{\"id\":\"finds\",\"criterion\":\"A search finds a note\",\"run\":[\"make\",\"test-search\"],\"timeout\":90},{\"id\":\"fast\",\"criterion\":\"It answers at once\",\"run\":[\"sh\",\"-c\",\"true\"]}]"
static void epic_measured_cases(const char *root, json_object *list);
/* Criteria are kept as written, and an epic without them has no such member. */
static void epic_criteria_cases(const char *base) {
    json_object *source = f_parse(EPIC_SAMPLE), *errors = json_object_new_array(), *draft = epic_normal(source, errors), *again, *list;
    char root[F_PATH];
    struct epic epic;
    assert(draft && !f_field(draft, "done_when") && !f_path(root, sizeof(root), base, "epic-goal"));
    json_object_put(draft);
    json_object_object_add(source, "done_when", f_parse_value(EPIC_CRITERIA_SAMPLE));
    draft = epic_normal(source, errors); list = f_field(draft, "done_when");
    assert(draft && json_object_array_length(list) == 2 && epic_criterion_seconds(json_object_array_get_idx(list, 0)) == 90 &&
           epic_criterion_seconds(json_object_array_get_idx(list, 1)) == EPIC_CHECK_SECONDS);
    again = epic_normal(draft, errors); assert(again && json_object_equal(again, draft)); json_object_put(again);
    json_object_object_add(draft, "id", json_object_new_string("e"));
    epic_file(root, "epics/e/draft.json", json_object_to_json_string(draft));
    /* Nothing was measured. */
    assert(epic_load(&epic, root, "e", "draft.json", root) && epic.criteria == 2 && !epic.passing && !epic.measured[0] && !epic.current);
    assert(epic.criterion[0].verdict == EPIC_UNMEASURED && !strcmp(epic.criterion[1].id, "fast")); epic_free(&epic);
    epic_measured_cases(root, list);
    json_object_put(draft); json_object_put(errors); json_object_put(source);
}
static void epic_measured_cases(const char *root, json_object *list) {
    struct epic epic;
    /* The latest measurement that ran them all counts, on the commit it names. */
    epic_file(root, "epics/e/goal/latest", "abc1\n"); epic_file(root, "epics/e/goal/abc1/finds", "pass"); epic_file(root, "epics/e/goal/abc1/fast", "fail\texit 2");
    epic_file(root, "epics/e/goal/ffff/fast", "pass");
    /* Results count only for the criteria that were measured. */
    assert(epic_load(&epic, root, "e", "draft.json", root) && !epic.passing && !epic.measured[0] && epic.criterion[0].verdict == EPIC_UNMEASURED); epic_free(&epic);
    epic_file(root, "epics/e/goal/abc1/" EPIC_MEASURED_CRITERIA, "[]");
    assert(epic_load(&epic, root, "e", "draft.json", root) && !epic.passing && !epic.measured[0]); epic_free(&epic);
    epic_file(root, "epics/e/goal/abc1/" EPIC_MEASURED_CRITERIA, json_object_to_json_string_ext(list, JSON_C_TO_STRING_PLAIN));
    assert(epic_load(&epic, root, "e", "draft.json", root) && epic.passing == 1 && !strcmp(epic.measured, "abc1") && !epic.current);
    assert(epic.criterion[0].verdict == EPIC_PASS && epic.criterion[1].verdict == EPIC_FAIL && !strcmp(epic.criterion[1].detail, "exit 2") && !epic.criterion[1].fell);
    epic_free(&epic);
    /* What passed in the measurement before and fails now fell. */
    epic_file(root, "epics/e/goal/before", "ffff\n");
    assert(epic_load(&epic, root, "e", "draft.json", root) && !epic.criterion[1].fell); epic_free(&epic);
    epic_file(root, "epics/e/goal/ffff/" EPIC_MEASURED_CRITERIA, json_object_to_json_string_ext(list, JSON_C_TO_STRING_PLAIN));
    assert(epic_load(&epic, root, "e", "draft.json", root) && epic.criterion[1].fell && !epic.criterion[0].fell); epic_free(&epic);
    /* A record that says neither is no result. */
    epic_file(root, "epics/e/goal/abc1/finds", "passed, I promise");
    assert(epic_load(&epic, root, "e", "draft.json", root) && !epic.passing && epic.criterion[0].verdict == EPIC_UNMEASURED); epic_free(&epic);
}

/* What an agent of a part hears besides its instructions: the goal, the other
 * parts, and from the epic's records the handoffs of the parts it needs and
 * the decisions. A step that fixes rejected work keeps Hydra's own words. */
static json_object *briefed(json_object *epic, const char *directory, const char *part) {
    json_object *plan = epic_part_plan(epic, part, 1);
    assert(plan);
    json_object_object_add(json_object_array_get_idx(f_field(plan, "steps"), 1), "agent", json_object_new_string("mend"));
    json_object_object_add(json_object_array_get_idx(f_field(plan, "steps"), 1), "fixes", json_object_new_string("a"));
    epic_brief(plan, epic, directory, part);
    assert(!strcmp(f_string(json_object_array_get_idx(f_field(plan, "steps"), 1), "agent"), "mend"));
    return plan;
}
static const char *briefed_text(json_object *plan) { return f_string(json_object_array_get_idx(f_field(plan, "steps"), 0), "agent"); }
/* A handoff reaches the parts that need its part, and no other. */
static void epic_handoff_cases(json_object *epic, const char *directory) {
    char path[F_PATH];
    json_object *plan;
    assert(!f_format(path, sizeof(path), "%s/parts/ui/handoff", directory) && !f_write(path, "Step a: built the list\n", 23, true));
    assert(!f_format(path, sizeof(path), "%s/decisions", directory) && !f_write(path, "ui\tLists are files\n-\tNo colours\nbroken line\n", 44, true));
    plan = briefed(epic, directory, "whole");
    assert(strstr(briefed_text(plan), "[ui]\nStep a: built the list\n") && strstr(briefed_text(plan), "- ui (merged into the epic's branch): Do it\n"));
    assert(strstr(briefed_text(plan), "- Lists are files (ui)\n- No colours (the user)\n") && !strstr(briefed_text(plan), "broken line")); json_object_put(plan);
    plan = briefed(epic, directory, "ui");
    assert(!strstr(briefed_text(plan), "[ui]") && strstr(briefed_text(plan), "- No colours (the user)")); json_object_put(plan);
}
/* Instructions that fill the prompt stay as they are; shorter ones get as
 * much background as fits. */
static void epic_brief_limit_cases(json_object *epic, const char *directory) {
    char *long_note = malloc(PLAN_PROMPT_LIMIT);
    json_object *plan = epic_part_plan(epic, "ui", 1);
    assert(long_note && plan);
    memset(long_note, 'n', PLAN_PROMPT_LIMIT - 1U); long_note[PLAN_PROMPT_LIMIT - 1U] = '\0';
    json_object_object_add(json_object_array_get_idx(f_field(plan, "steps"), 0), "agent", json_object_new_string(long_note));
    epic_brief(plan, epic, directory, "ui");
    assert(!strcmp(briefed_text(plan), long_note));
    long_note[PLAN_PROMPT_LIMIT - 600U] = '\0';
    json_object_object_add(json_object_array_get_idx(f_field(plan, "steps"), 0), "agent", json_object_new_string(long_note));
    epic_brief(plan, epic, directory, "ui");
    assert(strlen(briefed_text(plan)) <= PLAN_PROMPT_LIMIT && strlen(briefed_text(plan)) > strlen(long_note));
    assert(strstr(briefed_text(plan), HYDRA_TEXT_CUT));
    json_object_put(plan); free(long_note);
}
static void epic_notes_cases(const char *root) {
    json_object *draft = f_parse(EPIC_SAMPLE), *errors = json_object_new_array(), *epic, *plan;
    char directory[F_PATH], path[F_PATH];
    assert(!f_format(directory, sizeof(directory), "%s/notes-epic", root) && !f_format(path, sizeof(path), "%s/parts/ui", directory) && !f_mkdirs(path));
    json_object_object_add(draft, "done_when", f_parse_value("[{\"id\":\"finds\",\"criterion\":\"A search finds it\",\"run\":[\"make\",\"find\"]}]"));
    assert((epic = epic_normal(draft, errors)));
    plan = briefed(epic, NULL, "whole");
    assert(!strncmp(briefed_text(plan), "x\n\n---\n", 7) && strstr(briefed_text(plan), "This is the part whole of the epic a-notes-app-with-search."));
    assert(strstr(briefed_text(plan), "- finds: A search finds it (command: make find)") && strstr(briefed_text(plan), "- search: Find\n"));
    assert(!strstr(briefed_text(plan), "[ui]") && !strstr(briefed_text(plan), "Decisions taken")); json_object_put(plan);
    epic_handoff_cases(epic, directory);
    epic_brief_limit_cases(epic, directory);
    json_object_put(epic); json_object_put(errors); json_object_put(draft);
}

/* A run under way whose driver gave no sign of life for a while is stalled; a
 * fresh heartbeat, or a run that waits for the user, is not. */
static void epic_stall_cases(const char *base) {
    json_object *source = f_parse(EPIC_SAMPLE), *errors = json_object_new_array(), *draft = epic_normal(source, errors);
    char root[F_PATH], beat[32];
    struct epic epic;
    assert(draft && !f_path(root, sizeof(root), base, "epic-stall"));
    json_object_object_add(draft, "id", json_object_new_string("e"));
    epic_file(root, "epics/e/draft.json", json_object_to_json_string(draft));
    epic_file(root, "workflows/runs/run_1/epic", "e\tui\n"); epic_file(root, "workflows/runs/run_1/state", "running\n");
    assert(!f_format(beat, sizeof(beat), "%ld\n", (long)time(NULL) - 10));
    epic_file(root, "workflows/runs/run_1/heartbeat-at", beat);
    assert(epic_load(&epic, root, "e", "draft.json", root) && epic.part[1].state == EPIC_RUNNING && !epic.part[1].stalled); epic_free(&epic);
    assert(!f_format(beat, sizeof(beat), "%ld\n", (long)time(NULL) - 2 * EPIC_STALL_SECONDS));
    epic_file(root, "workflows/runs/run_1/heartbeat-at", beat);
    assert(epic_load(&epic, root, "e", "draft.json", root) && epic.part[1].stalled && epic.part[1].quiet >= 2 * EPIC_STALL_SECONDS); epic_free(&epic);
    epic_file(root, "workflows/runs/run_1/state", "waiting-approval\n");
    assert(epic_load(&epic, root, "e", "draft.json", root) && epic.part[1].state == EPIC_ASKING && !epic.part[1].stalled); epic_free(&epic);
    json_object_put(draft); json_object_put(errors); json_object_put(source);
}
