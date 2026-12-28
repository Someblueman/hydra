#include "fleet/approval/approval.h"
#include "fleet/agent/agent.h"
#include "fleet/reports/reports.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/workflow/workflow_data.h"
#include <dirent.h>
#include <stdlib.h>
#include <string.h>

bool graph_load(struct graph *graph, const char *run) {
    char path[F_PATH], *rest = NULL; size_t lines = 1;
    *graph = (struct graph){.text = f_path(path, sizeof(path), run, "graph.tsv") ? NULL : f_read(path, F_LIMIT)};
    if (!graph->text) return false;
    for (const char *at = graph->text; *at; at++) lines += *at == '\n';
    if (!(graph->steps = calloc(lines, sizeof(*graph->steps)))) return false;
    for (char *line = strtok_r(graph->text, "\n", &rest); line; line = strtok_r(NULL, "\n", &rest)) {
        struct graph_step *step = &graph->steps[graph->count]; size_t at = 0;
        if (strncmp(line, "step\t", 5)) continue;
        for (; at < GRAPH_FIELDS; at++) {
            step->field[at] = line; line += strcspn(line, "\t");
            if (*line) *line++ = '\0';
        }
        graph->count++;
    }
    return true;
}
void graph_free(struct graph *graph) { free(graph->text); free(graph->steps); *graph = (struct graph){0}; }
const struct graph_step *graph_find(const struct graph *graph, const char *id) {
    for (size_t i = 0; i < graph->count; i++) if (!strcmp(graph->steps[i].field[GRAPH_ID], id)) return &graph->steps[i];
    return NULL;
}

/* binding.tsv while it is made. A digest is left open and the file noted, so
 * that git is asked for all of them at once. */
#define OPEN '\001'
struct evidence { struct hydra_text text; char **paths; size_t count, room; bool failed; };
static void line(struct evidence *made, const char *name, const char *value) { hydra_text_format(&made->text, "%s\t%s\n", name, value); }
static void digest_later(struct evidence *made, const char *directory, const char *name) {
    char path[F_PATH];
    if (wdr_grow((void **)&made->paths, &made->room, made->count, sizeof(*made->paths)) || f_path(path, sizeof(path), directory, name) || !(made->paths[made->count] = strdup(path))) { made->failed = true; return; }
    made->count++;
    hydra_text_format(&made->text, "%c", OPEN);
}
static void digest_line(struct evidence *made, const char *directory, const char *name) {
    hydra_text_format(&made->text, "%s\t", name); digest_later(made, directory, name); hydra_text_add(&made->text, "\n");
}
static char *evidence_text(struct evidence *made) {
    char (*digests)[WB_DIGEST] = calloc(made->count + 1, sizeof(*digests)), *open_text = hydra_text_take(&made->text), *at, *hole; struct hydra_text text = {0}; size_t next = 0;
    if (digests && open_text && !made->failed && wb_digests(made->paths, made->count, true, digests)) {
        for (at = open_text; (hole = strchr(at, OPEN)) && next < made->count; at = hole + 1) { *hole = '\0'; hydra_text_format(&text, "%s%s", at, digests[next++]); }
        hydra_text_add(&text, at);
    } else text.failed = true;
    for (size_t i = 0; i < made->count; i++) free(made->paths[i]);
    free(made->paths); free(digests); free(open_text);
    return hydra_text_take(&text);
}

static int visible(const struct dirent *entry) { return entry->d_name[0] != '.'; }
static int by_name(const struct dirent **left, const struct dirent **right) { return strcmp((*left)->d_name, (*right)->d_name); }
/* Text that will steer the agent at its next step is part of what is approved. */
static void steering(struct evidence *made, const char *head) {
    char queue[F_PATH], metadata[F_PATH], path[F_PATH], *text; struct dirent **entries = NULL; int count;
    if (f_path(queue, sizeof(queue), head, "messages/queue") || f_path(metadata, sizeof(metadata), head, "messages/metadata")) { made->failed = true; return; }
    count = scandir(queue, &entries, visible, by_name);
    for (int i = 0; i < count; i++) {
        const char *name = entries[i]->d_name;
        text = f_path(path, sizeof(path), metadata, name) ? NULL : f_read(path, F_LIMIT);
        if (text && (!strncmp(text, "delivery=safe-point\n", 20) || strstr(text, "\ndelivery=safe-point\n"))) {
            hydra_text_format(&made->text, "steering\t%s\t", name); digest_later(made, queue, name);
            hydra_text_add(&made->text, "\t"); digest_later(made, metadata, name); hydra_text_add(&made->text, "\n");
        }
        free(text); free(entries[i]);
    }
    free(entries);
}
static bool profile_digest(const char *profile, char digest[WB_DIGEST]) {
    char *argv[] = {(char *)"contract", (char *)profile, NULL}; json_object *contract = agent_profile_cli(2, argv);
    bool done = json_object_get_boolean(f_field(contract, "ok")) && wb_text_digest(json_object_to_json_string_ext(contract, JSON_C_TO_STRING_PLAIN), digest);
    json_object_put(contract);
    return done;
}
static void profiles(struct evidence *made, const struct graph *graph) {
    char digest[WB_DIGEST];
    for (size_t i = 0; i < graph->count && !made->failed; i++) {
        char *const *field = graph->steps[i].field;
        if (strcmp(field[GRAPH_KIND], "exec") || !*field[GRAPH_PROFILE] || !strcmp(field[GRAPH_PROFILE], "-")) continue;
        if (profile_digest(field[GRAPH_PROFILE], digest)) hydra_text_format(&made->text, "profile\t%s\t%s\n", field[1], digest);
        else made->failed = true;
    }
}
static void dependency(struct evidence *made, const char *run, const char *id) {
    static const char *const files[] = {"exit-code", "stdout", "stderr", "outputs.json"}; char step[F_PATH], attempt[F_PATH]; int64_t number;
    if (f_format(step, sizeof(step), "%s/steps/%s", run, id) || !f_record_is(step, "state", "succeeded") || (number = f_record_number(step, "authoritative-attempt")) < 1 || f_format(attempt, sizeof(attempt), "%s/attempt-%lld", step, (long long)number)) { made->failed = true; return; }
    hydra_text_format(&made->text, "dependency\t%s\t%lld\n", id, (long long)number);
    for (size_t i = 0; i < 4; i++) if (f_record_has(attempt, files[i])) digest_line(made, attempt, files[i]);
}
static void dependencies(struct evidence *made, const char *run, const struct graph_step *step) {
    char *needs = step ? strdup(step->field[GRAPH_NEEDS]) : NULL, *rest = NULL;
    if (!needs) { made->failed = true; return; }
    for (char *id = strtok_r(needs, ",", &rest); id; id = strtok_r(NULL, ",", &rest)) if (strcmp(id, "-")) dependency(made, run, id);
    free(needs);
}
static bool identifier(const char *text) { return !strncmp(text, "run_", 4) || !strncmp(text, "claim_", 6) || !strncmp(text, "evt_", 4); }
static void last_gate(struct evidence *made, const char *head, const char *name) {
    static const char *const files[] = {"status", "argv", "head-commit", "worktree-hash", "stdout", "stderr"}; char gate[F_PATH], run[F_PATH], id[64];
    if (f_format(gate, sizeof(gate), "%s/gates/%s", head, name)) { made->failed = true; return; }
    if (!f_record_has(gate, "latest-run")) return;
    f_record_copy(gate, "latest-run", id, sizeof(id));
    if (!identifier(id) || strchr(id, '/') || f_format(run, sizeof(run), "%s/runs/%s", gate, id)) { made->failed = true; return; }
    line(made, "gate", id);
    for (size_t i = 0; i < 6; i++) digest_line(made, run, files[i]);
}
static bool gate_name(const char *name) {
    return *name && strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") == strlen(name) && !strchr("._-", *name);
}
static void data(struct evidence *made, const char *run) {
    char hash[WB_DIGEST];
    if (!f_record_has(run, "data-hash")) return;
    f_record_copy(run, "data-hash", hash, sizeof(hash));
    line(made, "data", hash);
    hydra_text_add(&made->text, "inputs\t"); digest_later(made, run, "inputs.json"); hydra_text_add(&made->text, "\n");
}
static void collect(struct evidence *made, const char *run, const char *step, const struct report_head *head, const char *gate) {
    char value[WB_DIGEST], fingerprint[65], worktree[F_PATH]; struct graph graph;
    f_record_copy(head->head.directory, "worktree", worktree, sizeof(worktree));
    if (wd_fingerprint(worktree, fingerprint) || !graph_load(&graph, run)) { made->failed = true; return; }
    f_record_copy(run, "definition-hash", value, sizeof(value)); line(made, "definition", value);
    f_record_copy(run, "base-commit", value, sizeof(value)); line(made, "base", value);
    line(made, "head", head->head.id); line(made, "instance", head->instance); line(made, "worktree", fingerprint);
    data(made, run);
    steering(made, head->head.directory);
    profiles(made, &graph);
    dependencies(made, run, graph_find(&graph, step));
    last_gate(made, head->head.directory, gate);
    graph_free(&graph);
}
bool approval_bind(const struct approval_run *run, const char *step, const char *head, const char *gate, struct approval_binding *binding) {
    struct evidence made = {0}; struct report_head found;
    *binding = (struct approval_binding){0};
    if (!wb_match(run->directory) || !gate_name(gate) || !report_head_load(&found, head)) return false;
    collect(&made, run->directory, step, &found, gate);
    binding->text = evidence_text(&made);
    return binding->text && wb_text_digest(binding->text, binding->digest);
}
