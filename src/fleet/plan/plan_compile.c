#define _XOPEN_SOURCE 700
#include "fleet/support/json.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "fleet/away/away.h"
#include "fleet/plan/plan.h"
#include "fleet/plan/plan_review.h"
#include "fleet/plan/plan_push.h"
#include "fleet/task/task.h"
#include "fleet/workflow/workflow_data.h"
#include "fleet/agent/agent.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Lowered plans are Hydra state: private whatever the caller's umask. */
static FILE *create_private(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    FILE *file = fd < 0 ? NULL : fdopen(fd, "w");
    if (fd >= 0 && !file) close(fd);
    return file;
}
static void list(FILE *file, json_object *array) {
    size_t i;
    for (i = 0; i < json_object_array_length(array); i++) fprintf(file, "%s%s", i ? "," : "", f_text(json_object_array_get_idx(array, i)));
}
static void task_graph_args(FILE *graph, json_object *step) {
    if (strcmp(f_string(step, "kind"), "task")) return;
    json_object *args = f_field(step, "args");
    fprintf(graph, "task_args\t%s\t%s", f_string(step, "id"), f_string(args, "task_input"));
    if (f_string(args, "source_step")) fprintf(graph, "\t%s", f_string(args, "source_step"));
    fputc('\n', graph);
}
static void yaml_arg(FILE *yaml, const char *key, json_object *value) {
    /* The published syntax has no merge, push or checks steps: the run's hooks
     * name this one, and Hydra does the work instead of this command. */
    bool merge = !strcmp(key, "merge"), push = !strcmp(key, "push");
    if (push || !strcmp(key, "checks")) { fprintf(yaml, "      argv: [%s]\n", push ? PLAN_PUSH_COMMAND : PLAN_CHECKS_COMMAND); return; }
    if (!strcmp(key, "away")) { fputs("      argv: [" AWAY_COMMAND "]\n", yaml); return; }
    fprintf(yaml, "      %s: ", merge ? "argv" : key);
    if (merge || !strcmp(key, "argv")) { fputs(merge ? "[" PLAN_MERGE_COMMAND "," : "[", yaml); list(yaml, value); fputc(']', yaml); }
    else if (json_object_is_type(value, json_type_int)) fprintf(yaml, "%d", json_object_get_int(value));
    else fputs(f_text(value), yaml);
    fputc('\n', yaml);
}
static void step_arg(FILE *yaml, json_object *step, const char *key, json_object *value) {
    bool review = !strcmp(key, "review"), asked = review || !strcmp(key, "question") || !strcmp(key, "protect") || !strcmp(key, "checks");
    /* The published syntax cannot hold any question: the run reads it from the
     * compiled plan, and the request is named by its step. */
    if (plan_human(step) && asked) fprintf(yaml, "      name: %s\n", f_string(step, "id"));
    /* The run's hooks name what a review looks at, and the compiled plan which
     * step a fix or a repeated step follows. */
    else if (!review && strcmp(key, "fixes") && strcmp(key, "repeats") && strcmp(key, "pull_request") && strcmp(key, "plan")) yaml_arg(yaml, key, value);
}
/* Lower only already checked values. This projection uses the published YAML
 * syntax; its graph is also checked by the existing workflow data validator. */
int plan_lower(json_object *plan, const char *directory) {
    char path[F_PATH], graph_path[F_PATH]; FILE *yaml = NULL, *graph = NULL; int status = -1; size_t i;
    json_object *steps = f_field(plan, "steps"), *env = f_field(plan, "envelope");
    if (f_path(path, sizeof(path), directory, "workflow.yml") || f_path(graph_path, sizeof(graph_path), directory, "graph.tsv") ||
        !(yaml = create_private(path)) || !(graph = create_private(graph_path))) goto done;
    fprintf(yaml, "version: 1\nid: %s\ndata: data.json\nparallelism: %d\nresources:\n  disk_mb: %d\n  max_heads: %d\nsteps:\n",
        f_string(plan, "id"), json_object_get_int(f_field(env, "parallelism")), json_object_get_int(f_field(env, "disk_mb")), json_object_get_int(f_field(env, "max_heads")));
    for (i = 0; i < json_object_array_length(steps); i++) {
        json_object *step = json_object_array_get_idx(steps, i), *args = f_field(step, "args"), *needs = f_field(step, "needs");
        fprintf(yaml, "  - id: %s\n    kind: %s\n    needs: [", f_string(step, "id"), f_string(step, "kind")); list(yaml, needs);
        /* The other computer knows the plan by the run, so an away step that
         * was interrupted goes on with it. */
        fputs(plan_away_step(step) ? "]\n    retry: 3\n    retry_on: [interrupted]\n    retry_backoff: 5\n    idempotent: true\n    args:\n" : "]\n    retry: 0\n    idempotent: false\n    args:\n", yaml);
        json_object_object_foreach(args, key, value) step_arg(yaml, step, key, value);
        fprintf(graph, "step\t%s\t%s\t", f_string(step, "id"), f_string(step, "kind"));
        if (json_object_array_length(needs)) list(graph, needs); else fputc('-', graph);
        fputc('\n', graph);
        task_graph_args(graph, step);
    }
    if (ferror(yaml) || ferror(graph)) goto done;
    status = task_write_json(directory, "data.json", f_field(plan, "data"), false);
done:
    if (yaml && fclose(yaml)) status = -1;
    if (graph && fclose(graph)) status = -1;
    return status;
}
static json_object *source_binding(const char *source) {
    struct f_capture cap = {0}; char root[F_PATH], digest[65]; json_object *out = NULL;
    char *clean[] = {"diff", "--quiet", "HEAD", "--", NULL}, *head[] = {"rev-parse", "HEAD", NULL};
    if (!realpath(source, root) || task_git(root, clean, &cap)) goto done;
    f_capture_free(&cap);
    if (task_git(root, head, &cap) || wd_fingerprint(root, digest)) goto done;
    cap.out[strcspn(cap.out, "\r\n")] = '\0';
    out = json_object_new_object(); f_string_add(out, "root", root); f_string_add(out, "commit", cap.out); f_string_add(out, "sha256", digest);
done:
    f_capture_free(&cap); return out;
}
/* A bundle input is carried by the plan artifact itself; every other input is
 * a repository file of the bound source. */
static int bind_input(json_object *declaration, const char *source, const char *bundle, const char *path) {
    const char *origin = f_string(declaration, "source"); json_object *file;
    if (origin && !strcmp(origin, "bundle")) source = bundle;
    else if (origin && strcmp(origin, "repository")) return -1;
    if (task_file_copy(source, f_string(declaration, "path"), path) || !(file = wd_file(path, declaration))) return -1;
    f_string_add(declaration, "sha256", f_string(file, "sha256")); json_object_put(file); unlink(path);
    return 0;
}
/* Resolve only explicitly declared data and adapter contracts. No model calls,
 * probes, head creation, or recipe execution occur during compilation. */
static json_object *bind_inputs(json_object *data, const char *source, const char *scratch, int64_t limit, int64_t rounds) {
    char path[F_PATH], bundle[F_PATH]; int64_t total = 0; json_object *bound = plan_canonical(data), *inputs = f_field(bound, "inputs");
    if (f_path(path, sizeof(path), scratch, "input") || f_path(bundle, sizeof(bundle), scratch, "bundle")) goto bad;
    json_object_object_foreach(inputs, name, declaration) {
        (void)name;
        if (bind_input(declaration, source, bundle, path)) goto bad;
        total += json_object_get_int64(f_field(declaration, "max_bytes"));
    }
    {
        json_object *steps = f_field(bound, "steps");
        json_object_object_foreach(steps, id, step) {
            json_object *outputs = f_field(step, "outputs"); (void)id;
            if (!outputs) continue;
            json_object_object_foreach(outputs, name, declaration) { (void)name; total += rounds * json_object_get_int64(f_field(declaration, "max_bytes")); }
        }
    }
    if (total > limit) goto bad;
    return bound;
bad:
    json_object_put(bound); return NULL;
}
static json_object *profiles(json_object *plan) {
    json_object *steps = f_field(plan, "steps"), *out = json_object_new_object(); size_t i;
    for (i = 0; i < json_object_array_length(steps); i++) {
        json_object *args = f_field(json_object_array_get_idx(steps, i), "args"); const char *name = f_string(args, "profile"); json_object *profile;
        if (!name || f_field(out, name)) continue;
        profile = agent_profile(name); if (!profile || !agent_capability(profile, "prompt")) { json_object_put(profile); json_object_put(out); return NULL; }
        json_object_object_add(out, name, profile);
    }
    return out;
}
static json_object *context_files(json_object *plan, const char *source, const char *scratch, int64_t *bytes) {
    json_object *refs = f_field(plan, "context"), *files = json_object_new_object(); size_t i; char path[F_PATH];
    json_object *decl = f_parse("{\"type\":\"file\",\"max_bytes\":524288}");
    if (f_path(path, sizeof(path), scratch, "context")) goto bad;
    for (i = 0; i < json_object_array_length(refs); i++) {
        const char *ref = f_text(json_object_array_get_idx(refs, i)); json_object *file;
        if (!task_path(ref) || task_file_copy(source, ref, path) || !(file = wd_file(path, decl))) goto bad;
        *bytes += json_object_get_int64(f_field(file, "bytes")); json_object_object_add(files, ref, file); unlink(path);
    }
    json_object_put(decl); return files;
bad:
    json_object_put(decl); json_object_put(files); return NULL;
}
static bool complete_binding(json_object *plan, const char *source, const char *scratch, json_object *compiled, json_object *errors) {
    json_object *binding = f_field(compiled, "source"), *after; bool stable;
    if (f_number_is(plan, "schema_version", 2)) {
        json_object *tasks = plan_task_bindings(plan, f_field(compiled, "data"), binding, scratch, errors);
        if (!tasks) return false;
        json_object_object_add(compiled, "tasks", tasks);
        if (plan_reuse_environment(compiled, scratch, errors)) return false;
    }
    if (!plan_push_bind(plan, source, compiled, errors)) return false;
    after = source_binding(source); stable = after && json_object_equal(binding, after); json_object_put(after);
    if (!stable) { plan_error(errors, "source", "source_changed", "source changed while resolving inputs"); return false; }
    if (strlen(json_object_to_json_string_ext(compiled, JSON_C_TO_STRING_PLAIN)) > PLAN_LIMIT) {
        plan_error(errors, "$", "compiled_limit", "resolved artifact exceeds 256 KiB"); return false;
    }
    return true;
}
struct compile_parts {
    json_object *manifest, *binding, *adapters, *data, *context, *files;
    char *yaml;
};
static void compile_parts_free(struct compile_parts *parts) {
    free(parts->yaml); json_object_put(parts->manifest); json_object_put(parts->binding); json_object_put(parts->adapters);
    json_object_put(parts->data); json_object_put(parts->context); json_object_put(parts->files);
}
static bool compile_lower(json_object *expanded, const char *scratch, struct compile_parts *parts, json_object *errors) {
    char data_path[F_PATH], graph_path[F_PATH];
    if (plan_lower(expanded, scratch) || plan_bundle_write(parts->files, scratch) || f_path(data_path, sizeof(data_path), scratch, "data.json") ||
        f_path(graph_path, sizeof(graph_path), scratch, "graph.tsv") || !(parts->manifest = wd_manifest(data_path, graph_path))) {
        plan_error(errors, "data", "invalid_handoff", "invalid artifact types, bounds, paths or direct producer dependencies"); return false;
    }
    return true;
}
/* Lowers the expanded plan into scratch and binds its source, context, inputs and profiles. */
static bool compile_resolve(json_object *plan, json_object *expanded, const char *source, const char *scratch, struct compile_parts *parts, json_object *errors) {
    char yaml_path[F_PATH]; int64_t context_bytes = 0;
    json_object *env = f_field(plan, "envelope");
    if (!compile_lower(expanded, scratch, parts, errors)) return false;
    if (!(parts->binding = source_binding(source))) { plan_source_error(errors, source); return false; }
    if (!(parts->context = context_files(plan, source, scratch, &context_bytes))) { plan_error(errors, "context", "invalid_context", "context references must be bounded existing repository files; snapshot external sources first"); return false; }
    if (!(parts->data = bind_inputs(parts->manifest, source, scratch, json_object_get_int64(f_field(env, "artifact_bytes")) - context_bytes,
        1 + json_object_get_int64(f_field(env, "repair_budget"))))) {
        plan_error(errors, "data", "invalid_inputs_or_budget", "repository inputs must exist and match their type/digest; declared inputs and every reserved output round must fit the artifact envelope"); return false;
    }
    if (strlen(json_object_to_json_string_ext(parts->data, JSON_C_TO_STRING_PLAIN)) > WD_LIMIT) { plan_error(errors, "data", "bound_data_limit", "input digests make the resolved data manifest exceed 64 KiB"); return false; }
    if (!(parts->adapters = profiles(plan))) { plan_error(errors, "steps.args.profile", "unsupported_profile", "headless prompt profile is unavailable"); return false; }
    return !f_path(yaml_path, sizeof(yaml_path), scratch, "workflow.yml") && (parts->yaml = f_read(yaml_path, PLAN_LIMIT));
}
static json_object *compile_artifact(json_object *plan, json_object *policy, struct compile_parts *parts) {
    json_object *compiled = json_object_new_object(), *assets = plan_bundle_assets(parts->files);
    json_object_object_add(compiled, "schema_version", json_object_new_int(1));
    f_string_add(compiled, "compiler", PLAN_COMPILER);
    json_object_object_add(compiled, "plan", plan_canonical(plan)); json_object_object_add(compiled, "policy", plan_canonical(policy));
    json_object_object_add(compiled, "source", json_object_get(parts->binding)); json_object_object_add(compiled, "profiles", json_object_get(parts->adapters));
    json_object_object_add(compiled, "context", json_object_get(parts->context));
    json_object_object_add(compiled, "data", json_object_get(parts->data)); f_string_add(compiled, "workflow", parts->yaml);
    /* Only plans that use assets carry them, so legacy artifacts keep their bytes. */
    if (assets) json_object_object_add(compiled, "assets", assets);
    return compiled;
}
json_object *plan_compile(json_object *plan, json_object *policy, const char *source, json_object *assets, json_object *errors) {
    char scratch[] = "/tmp/hydra-plan-compile.XXXXXX";
    struct compile_parts parts = {0}; json_object *compiled = NULL, *normalized = NULL, *expanded = NULL;
    if (plan_validate(plan, policy, errors)) return NULL;
    parts.files = json_object_new_object();
    if (!(expanded = plan_expand(plan, assets, parts.files, errors))) { compile_parts_free(&parts); return NULL; }
    if (!mkdtemp(scratch)) { plan_error(errors, "$", "io_error", "cannot create compiler scratch directory"); json_object_put(expanded); compile_parts_free(&parts); return NULL; }
    normalized = plan_canonical(plan);
    if (compile_resolve(normalized, expanded, source, scratch, &parts, errors)) {
        compiled = compile_artifact(normalized, policy, &parts);
        if (!complete_binding(normalized, source, scratch, compiled, errors)) { json_object_put(compiled); compiled = NULL; }
    }
    compile_parts_free(&parts); json_object_put(normalized); json_object_put(expanded); f_remove_tree(scratch);
    return compiled;
}
/* Rebuilds the artifact's bundle inputs (inline prompts and assets) for admission. */
static int materialize_bundle(json_object *compiled, const char *directory) {
    json_object *files = json_object_new_object(), *errors = json_object_new_array(), *expanded;
    int status = -1;
    expanded = plan_expand(f_field(compiled, "plan"), f_field(compiled, "assets"), files, errors);
    if (expanded && (!json_object_object_length(files) || !plan_bundle_write(files, directory))) status = 0;
    json_object_put(expanded); json_object_put(files); json_object_put(errors); return status;
}
int plan_materialize(json_object *compiled, const char *directory) {
    char path[F_PATH]; const char *yaml = f_string(compiled, "workflow");
    if (!yaml || f_path(path, sizeof(path), directory, "workflow.yml") || f_write(path, yaml, strlen(yaml), false) ||
        task_write_json(directory, "data.json", f_field(compiled, "data"), false) || task_write_json(directory, "compiled.json", compiled, false)) return -1;
    return materialize_bundle(compiled, directory);
}
enum plan_admission plan_admission(json_object *compiled, const char *source, const char *accepted, json_object *errors, json_object **fresh) {
    char digest[65], expected[65]; json_object *recompiled;
    if (fresh) *fresh = NULL;
    if (!task_hex(accepted, 64)) return PLAN_DIGEST_FORMAT;
    if (plan_digest(compiled, digest)) return PLAN_UNDIGESTIBLE;
    if (strcmp(digest, accepted)) return PLAN_DIGEST_MISMATCH;
    recompiled = plan_compile(f_field(compiled, "plan"), f_field(compiled, "policy"), source, f_field(compiled, "assets"), errors);
    if (!recompiled) return PLAN_STALE;
    if (fresh) *fresh = recompiled;
    if (plan_digest(recompiled, expected) || strcmp(digest, expected)) { if (!fresh) json_object_put(recompiled); return PLAN_CHANGED; }
    if (!fresh) json_object_put(recompiled);
    return PLAN_ADMITTED;
}
/* Exit status 1 from show-ref means the ref is absent; 0 means it exists. */
static int ref_exists(const char *source, const char *prefix, const char *branch, char ref[PLAN_REF]) {
    struct f_capture cap = {0}; int status;
    char *argv[] = {"show-ref", "--verify", "--quiet", ref, NULL};
    if (snprintf(ref, PLAN_REF, "%s%s", prefix, branch) >= PLAN_REF) return -1;
    status = task_git(source, argv, &cap); f_capture_free(&cap);
    return status == 1 ? 0 : status == 0 ? 1 : -1;
}
int plan_heads_available(json_object *compiled, const char *source, char conflict[PLAN_REF]) {
    json_object *steps = f_field(f_field(compiled, "plan"), "steps"); size_t i;
    const char *const refs[] = {"refs/heads/", "refs/remotes/origin/"};
    for (i = 0; i < json_object_array_length(steps); i++) {
        const char *branch = f_string(f_field(json_object_array_get_idx(steps, i), "args"), "branch");
        if (!branch) continue;
        for (size_t r = 0; r < sizeof(refs) / sizeof(refs[0]); r++) {
            int status = ref_exists(source, refs[r], branch, conflict);
            if (status) return status;
        }
    }
    return 0;
}
