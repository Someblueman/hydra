#define _XOPEN_SOURCE 700
#include "fleet/centre/centre.h"
#include "fleet/plan/plan.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/workflow/run_status.h"
#include <stdlib.h>
#include <string.h>

#define TAIL_BYTES 8192L

/* A value of a record, or other when the file is missing. */
static void value(const char *label, const char *directory, const char *name, const char *other) {
    char *text = f_record_text(directory, name);
    printf("%s: %s\n", label, text && (*text || !other) ? text : other ? other : "");
    free(text);
}
static void tail(const char *directory, const char *name, const char *label) {
    char path[F_PATH], bytes[TAIL_BYTES]; FILE *file; size_t count;
    printf("\n%s (last %ld bytes)\n", label, TAIL_BYTES);
    if (f_path(path, sizeof(path), directory, name) || !f_record_file(directory, name) || !(file = fopen(path, "r"))) { puts("Not recorded."); return; }
    if (fseek(file, -TAIL_BYTES, SEEK_END)) rewind(file);
    count = fread(bytes, 1, sizeof(bytes), file); (void)fwrite(bytes, 1, count, stdout);
    (void)fclose(file);
    putchar('\n');
}

static bool step_evidence(const char *run, const char *step) {
    char directory[F_PATH], attempt[F_PATH], *attempts;
    if (f_format(directory, sizeof(directory), "%s/steps/%s", run, step) || !f_record_directory(directory, ".")) return false;
    attempts = f_record_text(directory, "attempts");
    printf("\nSelected step: %s\n", step); value("Observed state", directory, "state", NULL);
    printf("Attempt: %s\n", attempts ? attempts : "");
    if (!attempts || !*attempts || !strcmp(attempts, "0") || strspn(attempts, "0123456789") != strlen(attempts)) puts("No execution attempt recorded.");
    else if (!f_format(attempt, sizeof(attempt), "%s/attempt-%s", directory, attempts)) {
        value("Exit code", attempt, "exit-code", "unavailable");
        tail(attempt, "stdout", "Standard output"); tail(attempt, "stderr", "Standard error");
    }
    free(attempts);
    return true;
}

static bool request(const char *run, const char *steps, const char *step) {
    char directory[F_PATH], id[64], expires[32];
    if (f_path(directory, sizeof(directory), steps, step)) return false;
    f_record_copy(directory, "request-id", id, sizeof(id));
    if (!f_id(id) || f_format(directory, sizeof(directory), "%s/approvals/%s", run, id)) return false;
    f_record_copy(directory, "expires-at", expires, sizeof(expires));
    printf("\nRequest: %s\nStep: %s\n", id, step);
    value("State", directory, "state", NULL); value("Message", directory, "message", NULL);
    if (f_record_file(directory, "commit")) value("Commit", directory, "commit", NULL);
    value("Binding", directory, "binding-hash", NULL);
    printf("Expires (Unix seconds): %s\nEvidence: %s/binding.tsv\n", !strcmp(expires, "0") ? "none" : *expires ? expires : "unavailable", directory);
    value("Decision", directory, "decision/action", "none");
    return true;
}
static bool requests(const char *run) {
    char steps[F_PATH], name[F_PATH]; struct f_names names = {0}; size_t shown = 0; bool good;
    good = !f_path(steps, sizeof(steps), run, "steps") && f_names_load(&names, steps, "");
    for (size_t i = 0; good && i < names.count; i++) if (!f_format(name, sizeof(name), "%s/request-id", names.names[i]) && f_record_file(steps, name)) { shown++; good = request(run, steps, names.names[i]); }
    f_names_free(&names);
    if (good && !shown) puts("No recorded input requests.");
    return good;
}

/* Asks for the result as hydra workflow plan result does, which checks the
 * artifacts again. */
static const char *verdict(const char *run) {
    char *words[] = {(char *)"result-view", (char *)run, NULL}; json_object *refusal;
    if (!f_record_file(run, "compiled.json")) { puts("No compiled-plan verification contract is recorded for this run."); return "unavailable"; }
    if (!f_record_is(run, "state", "succeeded")) { puts("Not verified: the run has not succeeded."); return "pending"; }
    if (!(refusal = plan_cli(2, words))) { puts("VERIFIED: result retrieval rechecked the sealed artifacts."); return "verified"; }
    (void)f_emit(refusal); json_object_put(refusal);
    puts("VERIFICATION REFUSED: recorded success is not sufficient evidence.");
    return "refused";
}

static bool step_name(const char *name) { return *name >= 'a' && *name <= 'z' && !name[strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_-")]; }
int evidence_print(const char *run, const char *step) {
    char runs[F_PATH], directory[F_PATH], path[F_PATH]; const char *found;
    if (!f_id(run) || (strcmp(step, "-") && !step_name(step))) return 2;
    if (!run_status_runs(runs, "workflow", false) || !f_record_directory(runs, run) || f_path(directory, sizeof(directory), runs, run) || f_path(path, sizeof(path), directory, "retention.json")) return 1;
    printf("HYDRA_WORKFLOW_EVIDENCE\t1\t%s\t%s\n", run, step);
    if (!run_status_print_text(directory, run)) return 1;
    if (f_present(path) != F_MISSING) { puts("Evidence expired under the recorded retention policy.\nHYDRA_WORKFLOW_EVIDENCE_END\texpired"); return 0; }
    if (strcmp(step, "-") && !step_evidence(directory, step)) return 1;
    puts("\nInput requests (recorded binding, expiry and decision)");
    if (!requests(directory)) return 1;
    tail(directory, "workspace-controls.log", "Workspace control results");
    puts("\nArtifact verification");
    found = verdict(directory);
    printf("\nHYDRA_WORKFLOW_EVIDENCE_END\t%s\n", found);
    return 0;
}
