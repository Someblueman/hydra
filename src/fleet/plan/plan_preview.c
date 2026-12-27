#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <stdlib.h>
#include "fleet/away/away.h"
#include "fleet/support/json.h"
#include "fleet/plan/plan.h"
#include "fleet/task/task.h"
#include <string.h>

static void items(FILE *out, const char *label, json_object *array) {
    size_t i; fprintf(out, "%s:", label);
    for (i = 0; i < json_object_array_length(array); i++) fprintf(out, " %s%s", i ? ", " : "", f_text(json_object_array_get_idx(array, i)));
    fputc('\n', out);
}
static const char *preview_text(const char *value) { return value ? value : "-"; }
/* A bounded, single-line excerpt that never splits a UTF-8 sequence. */
#define PLAN_PROMPT_PREVIEW 240U
static void prompt_preview(json_object *compiled, const char *id, json_object *prompt, FILE *out) {
    const char *text = f_text(prompt); size_t length = strlen(text), shown = length, i; char name[80];
    json_object *decl;
    snprintf(name, sizeof(name), "prompt-%s", id);
    decl = f_field(f_field(f_field(compiled, "data"), "inputs"), name);
    if (shown > PLAN_PROMPT_PREVIEW) {
        shown = PLAN_PROMPT_PREVIEW;
        while (shown && ((unsigned char)text[shown] & 0xC0) == 0x80) shown--;
    }
    fprintf(out, "    prompt: %zu bytes, sha256 %s, input %s\n    prompt text: ", length, preview_text(f_string(decl, "sha256")), name);
    for (i = 0; i < shown; i++) fputc((unsigned char)text[i] < 32 || text[i] == 127 ? ' ' : text[i], out);
    fprintf(out, "%s\n", shown < length ? " [...] (full text: workflow plan show <compiled.json> --json)" : "");
}
static void step_preview(json_object *compiled, json_object *step, FILE *out) {
    const char *id = f_string(step, "id"), *head = f_string(f_field(step, "args"), "head");
    json_object *binding = f_field(f_field(compiled, "tasks"), id);
    if (binding) {
        json_object *spec = f_field(binding, "spec");
        fprintf(out, "  %s: %s/task on %s:%s; ", id, f_string(step, "role"), f_string(spec, "host"), f_string(spec, "project"));
        items(out, "after", f_field(step, "needs"));
        fprintf(out, "    recipe: %s\n", json_object_to_json_string_ext(spec, JSON_C_TO_STRING_PLAIN));
        fprintf(out, "    transport: %s\n", json_object_to_json_string_ext(f_field(binding, "destination"), JSON_C_TO_STRING_PLAIN));
    } else {
        json_object *args = plan_canonical(f_field(step, "args")), *prompt = json_object_get(f_field(args, "prompt"));
        json_object_object_del(args, "prompt");
        fprintf(out, "  %s: %s/%s on local:%s; ", id, f_string(step, "role"), f_string(step, "kind"), head ? head : f_string(args, "branch"));
        items(out, "after", f_field(step, "needs"));
        fprintf(out, "    recipe: %s\n", json_object_to_json_string_ext(args, JSON_C_TO_STRING_PLAIN));
        if (prompt) prompt_preview(compiled, id, prompt, out);
        json_object_put(prompt); json_object_put(args);
    }
}

static void preview_header(json_object *plan, json_object *compiled, json_object *env, FILE *out) {
    fprintf(out, "Plan %s (%s)\n", f_string(plan, "id"), f_string(compiled, "compiler"));
    if (away_host(plan)) fprintf(out, "Runs on: %s\n", strcmp(away_host(plan), AWAY_ANY) ? away_host(plan) : "a free computer");
    fprintf(out, "%s\n\n", f_string(plan, "objective"));
    items(out, "Context", f_field(plan, "context")); items(out, "Assumptions", f_field(plan, "assumptions")); items(out, "Open questions", f_field(plan, "questions"));
    items(out, "Hosts", f_field(env, "hosts")); items(out, "Tools", f_field(env, "tools")); items(out, "Effects", f_field(env, "effects")); items(out, "Declared repository writes", f_field(env, "writes"));
    fprintf(out, "Budgets: parallelism %d; wall time %d seconds; artifacts %lld bytes; heads %d; disk floor %d MiB; retries 0; repairs %d\n",
        json_object_get_int(f_field(env, "parallelism")), json_object_get_int(f_field(env, "timeout_seconds")),
        (long long)json_object_get_int64(f_field(env, "artifact_bytes")), json_object_get_int(f_field(env, "max_heads")), json_object_get_int(f_field(env, "disk_mb")), json_object_get_int(f_field(env, "repair_budget")));
}

static void preview_work(json_object *compiled, json_object *plan, FILE *out) {
    json_object *steps = f_field(plan, "steps");
    size_t i;
    fprintf(out, "%s\n", "\nWork:");
    for (i = 0; i < json_object_array_length(steps); i++) step_preview(compiled, json_object_array_get_idx(steps, i), out);
}

static void preview_deliverables(json_object *deliverables, FILE *out) {
    size_t i;
    fprintf(out, "%s\n", "\nDeliverables:");
    for (i = 0; i < json_object_array_length(deliverables); i++) {
        json_object *d = json_object_array_get_idx(deliverables, i);
        fprintf(out, "  %s: %s (%s/%s -> %s)\n", f_string(d, "id"), f_string(d, "description"), f_string(d, "step"), f_string(d, "output"), f_string(d, "destination"));
    }
}

static void preview_requirements(json_object *plan, FILE *out) {
    json_object *requirements = f_field(plan, "requirements"), *checks = f_field(plan, "checks");
    size_t i;
    fprintf(out, "%s\n", "\nRequired acceptance:");
    for (i = 0; i < json_object_array_length(requirements); i++) {
        json_object *r = json_object_array_get_idx(requirements, i);
        fprintf(out, "  %s: %s [deliverable %s, check %s]\n", f_string(r, "id"), f_string(r, "criterion"), f_string(r, "deliverable"), f_string(r, "check"));
    }
    for (i = 0; i < json_object_array_length(checks); i++) {
        json_object *c = json_object_array_get_idx(checks, i);
        fprintf(out, "  Check %s (%s): %s; %s/%s evaluates %s\n", f_string(c, "id"), f_string(c, "method"), f_string(c, "definition"), f_string(c, "step"), f_string(c, "report"), f_string(c, "deliverable"));
    }
}

static void preview_obligations(json_object *plan, FILE *out) {
    json_object *obligations = plan_obligations_projection(plan), *reviews = plan_obligations_reviews(plan);
    size_t i;
    fprintf(out, "\nOutcome obligations (structural reachability only):\n");
    for (i = 0; i < json_object_array_length(obligations); i++) {
        json_object *o = json_object_array_get_idx(obligations, i), *subject = f_field(o, "subject"), *evaluation = f_field(o, "evaluation");
        fprintf(out, "  %s: requirement %s; subject %s/%s/%s; %s via %s; structural=%s; semantic=%s%s\n",
            preview_text(f_string(o, "id")), preview_text(f_string(o, "requirement")), preview_text(f_string(subject, "deliverable")), preview_text(f_string(subject, "step")), preview_text(f_string(subject, "output")),
            preview_text(f_string(evaluation, "method")), preview_text(f_string(evaluation, "check")), preview_text(f_string(o, "structural_status")), preview_text(f_string(o, "semantic_status")),
            json_object_get_boolean(f_field(o, "derived")) ? " (derived legacy projection)" : "");
    }
    if (json_object_array_length(reviews)) fprintf(out, "Semantic review required: %zu obligation(s); structural compilation does not prove criterion adequacy.\n", json_object_array_length(reviews));
    json_object_put(obligations); json_object_put(reviews);
}

/* A proposal asset runs as written, so the review shows its text: the first
 * lines, each bounded without splitting a UTF-8 sequence, control bytes blanked. */
#define PLAN_ASSET_PREVIEW_LINES 40U
#define PLAN_ASSET_PREVIEW_WIDTH 200U
static void asset_line(const char *line, size_t length, FILE *out) {
    size_t shown = length, i;
    if (shown > PLAN_ASSET_PREVIEW_WIDTH) {
        shown = PLAN_ASSET_PREVIEW_WIDTH;
        while (shown && ((unsigned char)line[shown] & 0xC0) == 0x80) shown--;
    }
    fputs("      | ", out);
    for (i = 0; i < shown; i++) fputc((unsigned char)line[i] < 32 || line[i] == 127 ? ' ' : line[i], out);
    fputs(shown < length ? " [...]\n" : "\n", out);
}
static void asset_preview(json_object *compiled, const char *path, FILE *out) {
    const char *text = strncmp(path, "assets/", 7) ? NULL : f_string(f_field(compiled, "assets"), path + 7);
    size_t lines = 0;
    if (!text) return;
    fprintf(out, "    text:\n");
    while (*text) {
        size_t length = strcspn(text, "\n");
        if (lines++ < PLAN_ASSET_PREVIEW_LINES) asset_line(text, length, out);
        text += length + (text[length] == '\n');
    }
    if (lines > PLAN_ASSET_PREVIEW_LINES)
        fprintf(out, "      [...] %zu more lines (full text: workflow plan show <compiled.json> --json)\n", lines - PLAN_ASSET_PREVIEW_LINES);
}

static bool preview_inputs(json_object *compiled, FILE *out) {
    json_object *inputs = f_field(f_field(compiled, "data"), "inputs");
    if (!inputs) return true;
    if (!json_object_is_type(inputs, json_type_object)) return false;
    json_object_object_foreach(inputs, name, decl) {
        const char *origin = f_string(decl, "source");
        if (!f_string(decl, "path") || !task_hex(f_string(decl, "sha256"), 64)) return false;
        if (origin && !strcmp(origin, "bundle")) {
            fprintf(out, "Input %s: carried by this plan as %s, %lld bytes at most (%s)\n", name, f_string(decl, "path"),
                (long long)json_object_get_int64(f_field(decl, "max_bytes")), f_string(decl, "sha256"));
            asset_preview(compiled, f_string(decl, "path"), out);
        } else fprintf(out, "Input %s: %s (%s)\n", name, f_string(decl, "path"), f_string(decl, "sha256"));
    }
    return true;
}

static bool preview_valid(json_object *compiled, json_object *plan, json_object *errors, char digest[65]) {
    json_object *source = f_field(compiled, "source");
    if (plan_validate(plan, f_field(compiled, "policy"), errors) || plan_digest(compiled, digest) || !f_number_is(compiled, "schema_version", 1)) return false;
    if (!f_string(compiled, "compiler") || strcmp(f_string(compiled, "compiler"), PLAN_COMPILER)) return false;
    return f_string(source, "root") && f_string(source, "commit") && task_hex(f_string(source, "sha256"), 64);
}

static void preview_source(json_object *compiled, const char *digest, FILE *out) {
    json_object *source = f_field(compiled, "source");
    fprintf(out, "\nSource: %s\nSource commit: %s\nSource fingerprint: %s\nCompiler: %s\nAcceptance digest: %s\n",
        f_string(source, "root"), f_string(source, "commit"), f_string(source, "sha256"), PLAN_COMPILER, digest);
}

static int preview_write(json_object *compiled, FILE *out) {
    json_object *plan = f_field(compiled, "plan"), *errors = json_object_new_array(), *shown = NULL;
    char digest[65];
    int status = -1;
    if (!preview_valid(compiled, plan, errors, digest)) goto done;
    shown = plan_printable(plan);
    preview_header(shown, compiled, f_field(shown, "envelope"), out);
    preview_work(compiled, plan, out);
    preview_deliverables(f_field(shown, "deliverables"), out);
    preview_requirements(shown, out);
    preview_obligations(shown, out);
    preview_source(compiled, digest, out);
    if (!preview_inputs(compiled, out)) goto done;
    fprintf(out, "%s\n", "Run requires --accept with this exact digest. Policy is bound in the artifact.");
    fprintf(out, "%s\n", "Write scopes are declarations, not OS isolation. Coverage and structural obligation reachability are not proof that the objective is semantically satisfied.");
    status = ferror(out) ? -1 : 0;
done:
    json_object_put(shown); json_object_put(errors); return status;
}
/* The whole preview is cleaned again on its way out, for the recipes, paths
 * and script text read from the compiled plan itself. */
int plan_preview(json_object *compiled, FILE *out) {
    char *text = NULL; size_t size = 0; FILE *body = open_memstream(&text, &size);
    int status;
    if (!body) return -1;
    status = preview_write(compiled, body);
    if (fclose(body)) status = -1;
    if (!status) { plan_clean(text, true); if (fputs(text, out) < 0) status = -1; }
    free(text); return status;
}

/* A read-only projection for the dependency-free native UI. The full preview
 * is produced by the same implementation used by `plan show`, before emitting
 * any protocol bytes. Control bytes cannot introduce records or terminal input. */
static void tui_text(const char *text) {
    const unsigned char *p=(const unsigned char *)text;
    for (; *p; p++) putchar(*p<32 || *p==127 ? ' ' : *p);
}
int plan_tui(json_object *compiled) {
    FILE *preview=tmpfile();
    json_object *plan=f_field(compiled,"plan"), *steps=f_field(plan,"steps");
    char digest[65], *line=NULL;
    size_t capacity=0, i, lines=0;
    ssize_t length;
    int status=-1;
    if (!preview) return -1;
    if (plan_preview(compiled,preview) || plan_digest(compiled,digest) || fflush(preview) || fseek(preview,0,SEEK_SET)) goto done;
    puts("HYDRA_PLAN_TUI\t1");
    printf("P\t%s\t%s\t",digest,f_string(plan,"id")); tui_text(f_string(plan,"objective")); putchar('\n');
    for (i=0;i<json_object_array_length(steps);i++) {
        json_object *step=json_object_array_get_idx(steps,i), *needs=f_field(step,"needs");
        size_t j;
        printf("N\t%s\t%s\t%s\t",f_string(step,"id"),f_string(step,"kind"),f_string(step,"role"));
        if (!json_object_array_length(needs)) putchar('-');
        for (j=0;j<json_object_array_length(needs);j++) printf("%s%s",j ? "," : "",f_text(json_object_array_get_idx(needs,j)));
        putchar('\n');
    }
    while ((length=getline(&line,&capacity,preview))>=0) {
        if (length && line[length-1]=='\n') line[length-1]='\0';
        fputs("T\t",stdout); tui_text(line); putchar('\n'); lines++;
    }
    if (ferror(preview)) goto done;
    printf("Z\t%zu\t%zu\n",json_object_array_length(steps),lines);
    status=ferror(stdout) ? -1 : 0;
done:
    free(line); fclose(preview); return status;
}
