#define _XOPEN_SOURCE 700
#include "fleet/centre/centre.h"
#include "fleet/agent/agent.h"
#include "fleet/approval/approval.h"
#include "fleet/plan/plan.h"
#include "fleet/state/heads.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/workflow/run_status.h"
#include <stdlib.h>
#include <string.h>

#define RUNS_MOST 32U
#define STEPS_MOST 128U
#define NODES_MOST 512U
#define LINKS_MOST 512U

char *run_line(const char *directory, const char *name) {
    char *text = f_record_text(directory, name);
    for (char *at = text; at && *at; at++) if (*at == '\t' || *at == '\r') *at = ' ';
    if (text && *text) return text;
    free(text);
    return strdup("-");
}
bool attempt_exec(const char *attempt, char id[64]) {
    static const char json[] = "\"run_id\":\"", words[] = "Exec run "; char path[F_PATH], start[257], *at; FILE *file; size_t length;
    *id = '\0';
    if (f_path(path, sizeof(path), attempt, "stdout") || !(file = fopen(path, "r"))) return false;
    start[fread(start, 1, sizeof(start) - 1, file)] = '\0';
    (void)fclose(file);
    if ((at = strstr(start, json))) { at += sizeof(json) - 1; at[strcspn(at, "\"")] = '\0'; }
    else if (!strncmp(start, words, sizeof(words) - 1)) { at = start + sizeof(words) - 1; at[strcspn(at, "\n")] = '\0'; }
    length = at ? strlen(at) : 0;
    return length && length < 64 && f_valid_id(at, "run_") && !f_copy(id, 64, at);
}

/* --- the rows of one run --- */

struct run_rows { const char *directory, *id, *execs; struct graph graph; char *role_rows; bool plan; };

static void field(const char *before, char *value) { printf("%s%s", before, value ? value : "-"); free(value); }
static void run_row(const struct run_rows *run) {
    char *state = run_line(run->directory, "state"), *digest = run_line(run->directory, "plan-accepted"), *name = run_line(run->directory, "workflow-id");
    if (state && !strcmp(state, "running") && !run_owner_fresh(run->directory)) { free(state); state = strdup("stale"); }
    printf("W\t%s\t%s\t%s\t%s", run->id, name && strcmp(name, "-") ? name : "unavailable", state && strcmp(state, "-") ? state : "unavailable", run->plan ? "plan" : "workflow");
    free(name); free(state);
    field("\t", run_line(run->directory, "planning-branch")); field("\t", run_line(run->directory, "planning-head"));
    field("\t", run_line(run->directory, "created-at")); field("\t", run_line(run->directory, "completed-at"));
    printf("\t%.12s\n", digest ? digest : "-");
    free(digest);
}

/* What each step of a plan is for: recorded beside the run, or, for one of an
 * earlier release, in the plan itself. */
static void roles_load(struct run_rows *run) {
    char path[F_PATH]; json_object *compiled = NULL; size_t size; FILE *rows;
    if (!f_path(path, sizeof(path), run->directory, "plan-roles.tsv")) run->role_rows = f_read(path, F_LIMIT);
    if (run->role_rows || !run->plan || f_path(path, sizeof(path), run->directory, "compiled.json")) return;
    if (f_load_json(path, F_LIMIT, &compiled) == F_FOUND && (rows = open_memstream(&run->role_rows, &size))) { (void)plan_roles(compiled, rows); (void)fclose(rows); }
    json_object_put(compiled);
}
/* Finds the next line STEP ROLE KIND HEAD and its fields; false at the end. */
struct role { const char *step, *role, *kind, *head; int lengths[4]; };
static bool role_next(const char **at, struct role *role) {
    const char **fields[] = {&role->step, &role->role, &role->kind, &role->head};
    if (!*at || !**at) return false;
    for (size_t i = 0; i < 4; i++) {
        *fields[i] = *at; role->lengths[i] = (int)strcspn(*at, "\t\n"); *at += role->lengths[i];
        if (**at == '\t') ++*at;
    }
    *at += strcspn(*at, "\n"); if (**at) ++*at;
    return true;
}
static bool field_is(const char *field, int length, const char *value) { return strlen(value) == (size_t)length && !strncmp(field, value, (size_t)length); }
static void role_print(const struct run_rows *run, const char *step) {
    const char *at = run->role_rows; struct role role;
    while (role_next(&at, &role)) if (field_is(role.step, role.lengths[0], step) && role.lengths[1]) { printf("\t%.*s", role.lengths[1], role.role); return; }
    fputs("\t-", stdout);
}

static void receipt_row(const struct run_rows *run, const char *step, const char *attempts) {
    char attempt[F_PATH], exec[64], directory[F_PATH], path[F_PATH]; struct f_names heads = {0}; struct hydra_text row = {0}; char *text = NULL; const char *state = "pending";
    if (f_format(attempt, sizeof(attempt), "%s/steps/%s/attempt-%s", run->directory, step, attempts)) return;
    if (attempt_exec(attempt, exec) && !f_path(directory, sizeof(directory), run->execs, exec) && f_names_load(&heads, directory, "head_")) {
        for (size_t i = 0; !text && *state == 'p' && i < heads.count; i++) {
            if (f_format(path, sizeof(path), "%s/%s/agent.json", directory, heads.names[i]) || f_present(path) != F_FOUND) continue;
            state = "unavailable";
            if (agent_receipt_row(path, &row)) text = hydra_text_take(&row);
        }
    }
    f_names_free(&heads); hydra_text_free(&row);
    printf("E\t%s\t%s\t%s\t", run->id, step, attempts);
    if (text) puts(text); else printf("-\t%s\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\n", state);
    free(text);
}
static bool step_name(const char *name) { return *name >= 'a' && *name <= 'z' && !name[strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_-")]; }
static const char *step_head(const struct graph_step *step) {
    const char *head = step->field[strcmp(step->field[GRAPH_KIND], "spawn") ? GRAPH_HEAD : GRAPH_BRANCH];
    return *head ? head : "-";
}
static void step_row(const struct run_rows *run, const struct graph_step *step) {
    const char *id = step->field[GRAPH_ID], *profile = *step->field[GRAPH_PROFILE] ? step->field[GRAPH_PROFILE] : "-"; char directory[F_PATH], attempt[F_PATH], *attempts, *state; bool tried;
    if (f_format(directory, sizeof(directory), "%s/steps/%s", run->directory, id)) return;
    attempts = run_line(directory, "attempts"); state = run_line(directory, "state");
    tried = attempts && strspn(attempts, "0123456789") == strlen(attempts) && strtoll(attempts, NULL, 10) > 0;
    printf("N\t%s\t%s\t%s\t%s\t%s\t%s", run->id, id, step->field[GRAPH_KIND], state ? state : "-", tried ? attempts : "0", step->field[GRAPH_NEEDS]);
    role_print(run, id);
    printf("\t%s\t%s", step_head(step), profile); field("\t", run_line(directory, "started-at"));
    field("\t", tried && !f_format(attempt, sizeof(attempt), "%s/attempt-%s", directory, attempts) ? run_line(attempt, "completed-at") : strdup("-")); putchar('\n');
    if (tried && !strcmp(step->field[GRAPH_KIND], "exec") && strcmp(profile, "-")) receipt_row(run, id, attempts);
    free(attempts); free(state);
}

/* What the plan's steps do with a head; one that is only made is a worker's. */
static const char *head_class(const struct run_rows *run, const char *branch, const char *result) {
    const char *at = run->role_rows; struct role role; bool works = false, verifies = false;
    if (!run->plan) return "run";
    if (result && !strcmp(branch, result)) return "result";
    while (role_next(&at, &role)) {
        if (field_is(role.kind, role.lengths[2], "spawn") || !field_is(role.head, role.lengths[3], branch)) continue;
        if (field_is(role.role, role.lengths[1], "verify")) verifies = true; else works = true;
    }
    return verifies && !works ? "verifier" : "worker";
}
static void head_rows(const struct run_rows *run, size_t steps) {
    char *result = run_line(run->directory, "result-head");
    for (size_t i = 0; i < steps; i++) {
        const struct graph_step *step = &run->graph.steps[i]; const char *branch = step_head(step); char directory[F_PATH], *detail;
        if (strcmp(step->field[GRAPH_KIND], "spawn") || !strcmp(branch, "-") || !step_name(step->field[GRAPH_ID]) || f_format(directory, sizeof(directory), "%s/retirement/%s", run->directory, step->field[GRAPH_ID])) continue;
        printf("R\t%s\t%s\t%s\t%s", run->id, branch, step->field[GRAPH_ID], head_class(run, branch, result)); field("\t", run_line(directory, "state"));
        detail = run_line(directory, "detail"); printf("\t%.200s\n", detail ? detail : "-"); free(detail);
    }
    free(result);
}
/* False when there are more steps than the control centre draws. */
static bool step_rows(const struct run_rows *run, size_t *nodes) {
    size_t i, steps = 0;
    for (i = 0; i < run->graph.count; i++) {
        if (!step_name(run->graph.steps[i].field[GRAPH_ID])) { puts("X\tInvalid recorded step ID"); continue; }
        if (++steps > STEPS_MOST || *nodes >= NODES_MOST) { puts("X\tWorkflow exceeds visualization node limit"); break; }
        ++*nodes; step_row(run, &run->graph.steps[i]);
    }
    head_rows(run, i);
    return i == run->graph.count;
}
static bool run_rows(const char *runs, const char *execs, const char *id, size_t *nodes) {
    char directory[F_PATH]; struct run_rows run = {.directory = directory, .id = id, .execs = execs}; bool more = true;
    if (f_path(directory, sizeof(directory), runs, id)) return true;
    run.plan = f_record_file(directory, "compiled.json");
    run_row(&run);
    if (graph_load(&run.graph, directory)) { roles_load(&run); more = step_rows(&run, nodes); }
    else puts("X\tRecorded workflow graph unavailable");
    graph_free(&run.graph); free(run.role_rows);
    return more;
}

/* --- which runs --- */

struct listed { const char *id; char created[40]; bool ended; };
static int by_need(const void *left, const void *right) {
    const struct listed *a = left, *b = right; int order;
    if (a->ended != b->ended) return a->ended - b->ended;
    return (order = strcmp(b->created, a->created)) ? order : strcmp(a->id, b->id);
}
/* The runs that have not ended first, then the newest: their IDs are random. */
static struct listed *runs_order(const struct f_names *names, const char *runs, size_t *count) {
    struct listed *all = calloc(names->count + 1, sizeof(*all)); char directory[F_PATH], state[32];
    for (size_t i = 0; all && i < names->count; i++) {
        struct listed *one = &all[*count];
        if (!f_valid_id(names->names[i], "run_") || !f_record_directory(runs, names->names[i]) || f_path(directory, sizeof(directory), runs, names->names[i])) continue;
        f_record_copy(directory, "state", state, sizeof(state)); f_record_copy(directory, "created-at", one->created, sizeof(one->created));
        one->id = names->names[i]; one->ended = !strcmp(state, "succeeded") || !strcmp(state, "failed") || !strcmp(state, "cancelled");
        ++*count;
    }
    if (*count) qsort(all, *count, sizeof(*all), by_need);
    return all;
}
int runs_print(void) {
    char project[F_PATH], id[64], runs[F_PATH], execs[F_PATH]; struct f_names names; struct listed *all; size_t count = 0, nodes = 0, at = 0; bool more = true;
    puts("HYDRA_WORKFLOW_TUI\t2");
    if (!f_project_directory(project, id) || f_path(runs, sizeof(runs), project, "workflows/runs") || f_path(execs, sizeof(execs), project, "exec")) return 0;
    if (!f_names_load(&names, runs, "run_") || !(all = runs_order(&names, runs, &count))) { f_names_free(&names); return 1; }
    for (; more && at < count && at < RUNS_MOST; at++) more = run_rows(runs, execs, all[at].id, &nodes);
    if (more && count > RUNS_MOST) printf("X\t%u of %zu runs shown: unfinished, then newest\n", RUNS_MOST, count);
    free(all); f_names_free(&names);
    return 0;
}

/* --- links --- */

static void run_links(const char *directory, const char *id, size_t *links) {
    struct graph graph; size_t own = 0;
    if (!graph_load(&graph, directory)) { graph_free(&graph); return; }
    for (size_t i = 0; i < graph.count && own < STEPS_MOST; i++) {
        const char *branch = step_head(&graph.steps[i]); size_t before = 0;
        while (before < i && strcmp(step_head(&graph.steps[before]), branch)) before++;
        if (before < i || !strcmp(branch, "-")) continue;
        own++;
        if (++*links <= LINKS_MOST) printf("L\t%s\t%s\n", id, branch);
    }
    graph_free(&graph);
}
int runs_links_print(void) {
    char runs[F_PATH], project[64], root[F_PATH], directory[F_PATH]; struct f_names names; size_t shown = 0, links = 0;
    if (!run_status_runs(runs, "workflow", false) || !f_project_id(project) || !f_project_checkout(root)) return 1;
    for (char *at = root; *at; at++) if (*at == '\t' || *at == '\r' || *at == '\n') *at = ' ';
    printf("HYDRA_WORKSPACE_LINKS\t1\nP\t%s\t%s\n", project, root);
    if (!f_names_load(&names, runs, "run_")) { f_names_free(&names); return 1; }
    for (size_t i = 0; i < names.count && shown < RUNS_MOST; i++) {
        if (!f_valid_id(names.names[i], "run_") || !f_record_directory(runs, names.names[i]) || f_path(directory, sizeof(directory), runs, names.names[i])) continue;
        shown++; run_links(directory, names.names[i], &links);
    }
    puts("Z");
    f_names_free(&names);
    return 0;
}
