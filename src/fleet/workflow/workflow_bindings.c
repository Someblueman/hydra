#include "fleet/workflow/workflow_bindings.h"
#include "fleet/definition/definition.h"
#include "fleet/plan/plan.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include "fleet/workflow/workflow_data.h"
#include "fleet/workflow/workflow_task.h"
#include <stdlib.h>
#include <string.h>

/* As many files as one command line surely takes. */
#define AT_ONCE 256U
static bool digests_of(char *const paths[], size_t count, bool filters, char (*digests)[WB_DIGEST]) {
    char *argv[AT_ONCE + 5] = {(char *)"git", (char *)"hash-object"}, *rest = NULL, *line; struct f_capture cap = {0}; size_t at = 2, found = 0;
    if (!filters) argv[at++] = (char *)"--no-filters";
    argv[at++] = (char *)"--";
    memcpy(argv + at, paths, count * sizeof(*argv));
    if (!f_run(argv, NULL, 0, 30, &cap) && !cap.status && cap.out)
        for (line = strtok_r(cap.out, "\n", &rest); line && found < count && !f_copy(digests[found], WB_DIGEST, line); line = strtok_r(NULL, "\n", &rest)) found++;
    f_capture_free(&cap);
    return found == count;
}
bool wb_digests(char *const paths[], size_t count, bool filters, char (*digests)[WB_DIGEST]) {
    size_t at = 0; bool good = true;
    for (; good && at < count; at += AT_ONCE) good = digests_of(paths + at, count - at < AT_ONCE ? count - at : AT_ONCE, filters, digests + at);
    return good;
}
bool wb_text_digest(const char *text, char digest[WB_DIGEST]) {
    char *argv[] = {(char *)"git", (char *)"hash-object", (char *)"--stdin", NULL}; struct f_capture cap = {0}; bool done;
    done = !f_run(argv, text, strlen(text), 30, &cap) && !cap.status && cap.out;
    if (done) { cap.out[strcspn(cap.out, "\n")] = '\0'; done = *cap.out && !f_copy(digest, WB_DIGEST, cap.out); }
    f_capture_free(&cap);
    return done;
}
static bool digest_recorded(const char *run, const char *file, const char *record) {
    char path[F_PATH], *paths[] = {path}, digest[1][WB_DIGEST];
    return !f_path(path, sizeof(path), run, file) && wb_digests(paths, 1, true, digest) && f_record_is(run, record, digest[0]);
}
static bool git_has(const char *commit) {
    char object[96], *argv[] = {(char *)"git", (char *)"cat-file", (char *)"-e", object, NULL}; struct f_capture cap = {0}; bool found;
    if (f_format(object, sizeof(object), "%s^{commit}", commit)) return false;
    found = !f_run(argv, NULL, 0, 30, &cap) && !cap.status;
    f_capture_free(&cap);
    return found;
}
static bool same_start(const char *run) {
    char project[64], base[80], *argv[] = {(char *)"git", (char *)"rev-parse", (char *)"HEAD", NULL}, *head; bool same;
    f_record_copy(run, "base-commit", base, sizeof(base));
    if (!f_record_is(run, "schema-version", "1") || !f_project_id(project) || !f_record_is(run, "project-id", project) || !*base || !git_has(base)) return false;
    /* A compiled plan guards what it copied at admission, not the checkout. */
    if (f_record_has(run, "compiled.json")) return true;
    head = f_answer_line(argv); same = head && !strcmp(head, base);
    free(head);
    return same;
}
static bool same_definition(const char *run) {
    char definition[F_PATH], graph[F_PATH], *expected = NULL, *recorded = NULL; bool same;
    if (!digest_recorded(run, "resolved.yml", "definition-hash") || f_path(definition, sizeof(definition), run, "resolved.yml") || f_path(graph, sizeof(graph), run, "graph.tsv")) return false;
    expected = definition_view(definition, "runtime", true); recorded = f_read(graph, F_LIMIT);
    same = expected && recorded && !strcmp(expected, recorded);
    free(expected); free(recorded);
    return same;
}
/* Whether an internal command about the run succeeds. */
static bool holds(json_object *(*command)(int argc, char **argv), const char *operation, const char *run) {
    char *argv[] = {(char *)operation, (char *)run, NULL}; json_object *answer = command(2, argv); bool ok = json_object_get_boolean(f_field(answer, "ok"));
    json_object_put(answer);
    return ok;
}
static bool same_data(const char *run) {
    char path[F_PATH], *reference; bool declared;
    if (f_path(path, sizeof(path), run, "resolved.yml") || !(reference = definition_view(path, "data", true))) return false;
    declared = reference[strspn(reference, "\n")] != '\0';
    free(reference);
    if (declared && !digest_recorded(run, "data.json", "data-hash")) return false;
    return !f_record_has(run, "data.json") || holds(wd_cli, "verify", run);
}
static bool has_tasks(const char *run) {
    char path[F_PATH], *graph = f_path(path, sizeof(path), run, "graph.tsv") ? NULL : f_read(path, F_LIMIT); bool found;
    found = graph && (!strncmp(graph, "task_args", 9) || strstr(graph, "\ntask_args"));
    free(graph);
    return found;
}
bool wb_match(const char *run) {
    return same_start(run) && same_definition(run) && same_data(run) && (!f_record_has(run, "compiled.json") || holds(plan_cli, "guard", run)) &&
        (!has_tasks(run) || holds(wt_cli, "verify", run));
}
int bindings_command(int argc, char **argv) { return argc != 1 ? 2 : wb_match(argv[0]) ? 0 : 1; }
