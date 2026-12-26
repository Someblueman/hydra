#define _XOPEN_SOURCE 700
#include "fleet/setup/setup.h"
#include "fleet/enrollment/enrollment.h"
#include "fleet/revocation/revocation.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include "fleet/task/task.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/*
 * The project step: a checkout of one local repository on the host, so that
 * a set-up host can start a head. The plan binds the branch and its exact
 * commit, the remote path and the way there:
 *   clone  the host reads the same commit from origin with its own Git access
 *   send   otherwise: the branch's history goes over SSH as a Git bundle
 * Either way the checkout is made in a private directory beside the path and
 * renamed into place only when it holds the commit, so an interrupted attempt
 * leaves nothing at the path and an existing path is never written. No
 * credential travels (one inside an origin URL is dropped), uncommitted files
 * stay here, and the repository's .hydra configuration is not trusted by it.
 */
#define PROJECT_GIT_SECONDS 600U
#define PROJECT_PLACE_SECONDS 1800U
#define PROJECT_ACCESS_SECONDS 20U
#define PROJECT_BUNDLE_LIMIT (256U * 1024U * 1024U)
#define PROJECT_CHANGES "creates only path (and its parent directories); an existing path is never written"
#define PROJECT_STAYS "uncommitted files, other branches and all credentials stay on this machine; .hydra commands are not trusted"

struct project {
    char top[F_PATH], branch[256], commit[65], origin[1024], path[F_PATH];
    bool clone; /* the host can read commit from origin itself */
};
/* What the host has at the path. */
enum remote_path { PATH_UNKNOWN, PATH_ABSENT, PATH_COMMIT, PATH_ORIGIN, PATH_OTHER };

static json_object *state_error(const struct setup_ctx *ctx) {
    return setup_error(ctx, "state_unavailable", "cannot record setup progress", "check $HYDRA_HOME/fleet/setup ownership and permissions, then rerun", NULL);
}

/* ---- The local repository ---- */
static int git(const char *directory, char *const args[], struct f_capture *cap) {
    char *argv[16] = {"git", "-c", "core.hooksPath=/dev/null", "-C", (char *)directory}; size_t i;
    for (i = 0; args[i] && i < 10; i++) argv[i + 5] = args[i];
    argv[i + 5] = NULL;
    return f_run(argv, NULL, 0, PROJECT_GIT_SECONDS, cap) ? -1 : cap->status;
}
/* The one line of output of a Git command, or -1. */
static int git_line(const char *directory, char *const args[], char *out, size_t size) {
    struct f_capture cap = {0}; size_t length; int status = -1;
    if (!git(directory, args, &cap) && (length = strlen(cap.out)) > 1 && cap.out[length - 1] == '\n') {
        cap.out[length - 1] = '\0';
        if (!strchr(cap.out, '\n')) status = f_copy(out, size, cap.out);
    }
    f_capture_free(&cap);
    return status;
}
/* The last '@' before the first '/' of a URL's rest: the end of its user part. */
static const char *user_end(const char *rest) {
    const char *end = rest + strcspn(rest, "/");
    while (end > rest) if (*--end == '@') return end;
    return NULL;
}
static bool https_origin(const char *rest, char *out, size_t size) {
    const char *user = user_end(rest);
    if (user) rest = user + 1;
    return *rest && *rest != '/' && !f_format(out, size, "https://%s", rest);
}
/* A user part with a ':' holds a password; a host is never an option. */
static bool ssh_origin(const char *rest) {
    const char *user = user_end(rest);
    return *rest != '-' && (!user || (user[1] != '-' && !memchr(rest, ':', (size_t)(user - rest))));
}
/* user@host:path. Without the user, host may be a name only this machine's SSH config knows. */
static bool scp_origin(const char *url) {
    const char *user = user_end(url), *colon = strchr(url, ':');
    return user && user != url && url[0] != '-' && user[1] != '-' && colon > user && colon < url + strcspn(url, "/");
}
/* An origin the host may use too: https without its user part (which can hold
 * a token), ssh://, or user@host:path. False for any other URL. */
static bool shared_origin(const char *url, char *out, size_t size) {
    const char *c;
    for (c = url; *c; c++) if (*c <= 0x20 || *c >= 0x7f || *c == '?' || *c == '#') return false;
    if (!strncmp(url, "https://", 8)) return https_origin(url + 8, out, size);
    if (strncmp(url, "ssh://", 6) ? !scp_origin(url) : !ssh_origin(url + 6)) return false;
    return !f_copy(out, size, url);
}
static json_object *invalid_project(const struct setup_ctx *ctx, const char *message, const char *recovery) {
    return setup_error(ctx, "project_invalid", message, recovery, NULL);
}
static json_object *read_project(const struct setup_ctx *ctx, const char *from, struct project *p) {
    char absolute[F_PATH], url[1024];
    char *top[] = {"rev-parse", "--show-toplevel", NULL}, *branch[] = {"symbolic-ref", "--quiet", "--short", "HEAD", NULL};
    char *commit[] = {"rev-parse", "--verify", "--quiet", "HEAD^{commit}", NULL}, *origin[] = {"config", "--get", "remote.origin.url", NULL};
    memset(p, 0, sizeof(*p));
    if (!realpath(from, absolute) || git_line(absolute, top, p->top, sizeof(p->top)))
        return invalid_project(ctx, "the project is not a Git checkout on this machine", "run the command inside the repository, or name it with --from DIR");
    if (git_line(p->top, branch, p->branch, sizeof(p->branch)))
        return invalid_project(ctx, "the repository is not on a branch", "check out the branch the host should start from, then rerun");
    if (git_line(p->top, commit, p->commit, sizeof(p->commit)))
        return invalid_project(ctx, "the repository has no commit yet", "commit something, then rerun");
    /* The configured URL: get-url would apply insteadOf, which can add a token. */
    if (git_line(p->top, origin, url, sizeof(url)) || !shared_origin(url, p->origin, sizeof(p->origin))) p->origin[0] = '\0';
    return NULL;
}
/* The repository's name: origin's last component, else the checkout's. */
static int project_name(const struct project *p, char *out, size_t size) {
    const char *text = p->origin[0] ? p->origin : p->top, *base = strrchr(text, '/'); size_t length;
    if (!base) base = strrchr(text, ':');
    if (!base || f_copy(out, size, base + 1)) return -1;
    length = strlen(out);
    if (length > 4 && !strcmp(out + length - 4, ".git")) out[length - 4] = '\0';
    return out[0] && out[0] != '.' && !strpbrk(out, " \t") ? 0 : -1;
}
static json_object *choose_path(struct setup_ctx *ctx, const char *to, struct project *p) {
    const char *home = f_string(setup_state_detail(ctx, "preflight"), "home"); char name[256];
    if (to) f_copy(p->path, sizeof(p->path), to);
    else if (!home || home[0] != '/' || project_name(p, name, sizeof(name)) || f_path(p->path, sizeof(p->path), home, name))
        return setup_error(ctx, "invalid_input", "cannot choose a path on the host for this repository", "name one with hydra remote project NAME --to /absolute/path", NULL);
    return revocation_blocked("project", p->path) ? revocation_error(ctx->command, "project", p->path) : NULL;
}

/* ---- The host ---- */
/* Runs script on the host's /bin/sh, whatever the login shell, with args as
 * $1 and up. The script holds no newline, backslash or '!', which login
 * shells treat differently inside quotes. */
static int host_script(struct setup_ctx *ctx, const char *script, const char *const *args, const char *input, size_t size,
                       unsigned seconds, struct f_capture *cap) {
    size_t used, room = strlen(script) * 4 + 64, i; char *command, *quoted; int status = -1;
    for (i = 0; args[i]; i++) room += strlen(args[i]) * 4 + 4;
    if (!(command = malloc(room))) return -1;
    if (!(quoted = f_quote(script))) goto done;
    used = (size_t)snprintf(command, room, "exec /bin/sh -c %s hydra-project", quoted);
    free(quoted);
    for (i = 0; args[i]; i++) {
        if (!(quoted = f_quote(args[i]))) goto done;
        used += (size_t)snprintf(command + used, room - used, " %s", quoted);
        free(quoted);
    }
    status = f_ssh_bounded(&ctx->remote, command, input, size, ctx->seconds, seconds, cap);
done:
    free(command);
    return status;
}
/* $1 path, $2 commit, $3 origin or empty: what is at the path. The origin
 * there is compared on the host, since it can hold a credential. */
static const char path_script[] =
    "if [ -e \"$1\" ] || [ -L \"$1\" ]; then :; else echo absent; exit 0; fi; "
    "top=$(git -C \"$1\" rev-parse --show-toplevel 2>/dev/null) && here=$(cd \"$1\" && pwd -P) && [ \"$top\" = \"$here\" ] || { echo other; exit 0; }; "
    "if git -C \"$1\" cat-file -e \"$2^{commit}\" 2>/dev/null; then echo commit; exit 0; fi; "
    "if [ -n \"$3\" ] && [ \"$(git -C \"$1\" config --get remote.origin.url)\" = \"$3\" ]; then echo origin; exit 0; fi; "
    "echo other";
/* PATH_UNKNOWN sets *error. */
static enum remote_path probe_path(struct setup_ctx *ctx, const struct project *p, json_object **error) {
    static const char *const words[] = {"", "absent\n", "commit\n", "origin\n", "other\n"};
    const char *const args[] = {p->path, p->commit, p->origin, NULL};
    struct f_capture cap = {0}; size_t i; enum remote_path found = PATH_UNKNOWN;
    if (host_script(ctx, path_script, args, NULL, 0, ctx->seconds + 30, &cap)) *error = setup_error(ctx, "transport_failed", "cannot start SSH", NULL, NULL);
    else if (cap.status) *error = setup_transport_error(ctx, f_transport_code(&cap), "cannot look at the project path on the host", cap.err, "check SSH access, then rerun hydra remote project NAME");
    else {
        for (i = 1; i < sizeof(words) / sizeof(words[0]); i++) if (!strcmp(cap.out, words[i])) found = (enum remote_path)i;
        if (!found) *error = setup_error(ctx, "invalid_response", "the host gave an unreadable answer about the project path", NULL, NULL);
    }
    f_capture_free(&cap);
    return found;
}
/* The host's own Git access, never asking and never trusting a new key. */
#define HOST_GIT "GIT_TERMINAL_PROMPT=0; GIT_SSH_COMMAND=\"ssh -o BatchMode=yes -o StrictHostKeyChecking=yes\"; export GIT_TERMINAL_PROMPT GIT_SSH_COMMAND; "
static const char access_script[] = HOST_GIT "git ls-remote -- \"$1\" \"refs/heads/$2\" </dev/null";
/* Whether the host reads exactly this commit from origin; any failure is no. */
static bool host_reads_origin(struct setup_ctx *ctx, const struct project *p) {
    const char *const args[] = {p->origin, p->branch, NULL}; size_t length = strlen(p->commit);
    struct f_capture cap = {0}; bool reads = false;
    if (!p->origin[0]) return false;
    if (!host_script(ctx, access_script, args, NULL, 0, ctx->seconds + PROJECT_ACCESS_SECONDS, &cap) && !cap.status)
        reads = !strncmp(cap.out, p->commit, length) && cap.out[length] == '\t';
    f_capture_free(&cap);
    return reads;
}

/* ---- The bundle ---- */
struct bundle { char *bytes; size_t size; };
static int read_bundle(const char *path, struct bundle *b, bool *large) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC); struct stat st; int status = -1;
    if (fd < 0) return -1;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0) goto done;
    if ((*large = st.st_size > (off_t)PROJECT_BUNDLE_LIMIT) || !(b->bytes = malloc((size_t)st.st_size))) goto done;
    while (b->size < (size_t)st.st_size) {
        ssize_t n = read(fd, b->bytes + b->size, (size_t)st.st_size - b->size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) goto done;
        b->size += (size_t)n;
    }
    status = 0;
done:
    close(fd);
    return status;
}
static json_object *make_bundle(struct setup_ctx *ctx, const struct project *p, struct bundle *b) {
    char scratch[] = "/tmp/hydra-project.XXXXXX", path[F_PATH], ref[300], shallow[16]; bool large = false; int failed;
    char *is_shallow[] = {"rev-parse", "--is-shallow-repository", NULL}, *create[] = {"bundle", "create", "--quiet", path, ref, NULL};
    struct f_capture cap = {0};
    if (git_line(p->top, is_shallow, shallow, sizeof(shallow)) || strcmp(shallow, "false"))
        return invalid_project(ctx, "this checkout is shallow, so its history cannot be sent, and the host cannot read this commit from origin itself",
                               "run git fetch --unshallow here, then rerun");
    snprintf(ref, sizeof(ref), "refs/heads/%s", p->branch);
    if (!mkdtemp(scratch)) return setup_error(ctx, "io_failed", "cannot create a private temporary directory", NULL, NULL);
    failed = f_path(path, sizeof(path), scratch, "source.bundle") || git(p->top, create, &cap) || read_bundle(path, b, &large);
    f_capture_free(&cap); f_remove_tree(scratch);
    if (large) return setup_error(ctx, "project_too_large", "this branch's history is over 256 MiB, too large to send over SSH, and the host cannot read this commit from origin itself",
                                  "push the branch and give the host its own Git access, or clone it on the host yourself, then rerun", NULL);
    return failed ? setup_error(ctx, "io_failed", "cannot pack the repository's history", "check git fsck and free space in /tmp, then rerun", NULL) : NULL;
}

/* ---- Plan ---- */
/* file exists in the commit (and has a line with pattern, when given). */
static bool commit_has(const struct project *p, const char *file, const char *pattern) {
    char object[384]; struct f_capture cap = {0}; bool found;
    char *exists[] = {"cat-file", "-e", object, NULL}, *grep[] = {"grep", "-q", "-e", (char *)pattern, (char *)p->commit, "--", (char *)file, NULL};
    snprintf(object, sizeof(object), "%s:%s", p->commit, file);
    found = !git(p->top, pattern ? grep : exists, &cap);
    f_capture_free(&cap);
    return found;
}
static json_object *plan_json(struct setup_ctx *ctx, const struct project *p) {
    json_object *plan = json_object_new_object(), *notes = json_object_new_array();
    f_string_add(plan, "host", ctx->remote.target);
    f_string_add(plan, "repository", p->top); f_string_add(plan, "branch", p->branch); f_string_add(plan, "commit", p->commit);
    f_string_add(plan, "path", p->path); f_string_add(plan, "method", p->clone ? "clone" : "send");
    if (p->origin[0]) f_string_add(plan, "origin", p->origin);
    f_string_add(plan, "changes", PROJECT_CHANGES); f_string_add(plan, "stays", PROJECT_STAYS);
    if (commit_has(p, ".gitmodules", NULL)) json_object_array_add(notes, json_object_new_string("submodules are not fetched"));
    if (!p->clone && commit_has(p, ".gitattributes", "filter=lfs")) json_object_array_add(notes, json_object_new_string("Git LFS files arrive as pointers"));
    if (json_object_array_length(notes)) json_object_object_add(plan, "notes", notes);
    else json_object_put(notes);
    return plan;
}
static json_object *detail_json(const struct project *p, const char *summary) {
    json_object *detail = json_object_new_object();
    f_string_add(detail, "summary", summary); f_string_add(detail, "repository", p->top); f_string_add(detail, "path", p->path);
    f_string_add(detail, "branch", p->branch); f_string_add(detail, "commit", p->commit);
    if (p->origin[0]) f_string_add(detail, "origin", p->origin);
    json_object_object_add(detail, "hydra_config", json_object_new_boolean(commit_has(p, ".hydra/config.yml", NULL)));
    return detail;
}
static json_object *finished(struct setup_ctx *ctx, const struct project *p, const char *how) {
    char summary[F_PATH + 400]; json_object *detail;
    snprintf(summary, sizeof(summary), "%s %s%s%.12s", p->path, how, how[0] ? "" : "at ", how[0] ? "" : p->commit);
    detail = detail_json(p, summary);
    return setup_finished(ctx, "project", "done", detail);
}
static json_object *path_taken(const struct setup_ctx *ctx, const struct project *p) {
    char message[F_PATH + 128];
    snprintf(message, sizeof(message), "%s already exists on the host and is not a checkout of this repository", p->path);
    return setup_error(ctx, "project_exists", message, "choose another path with hydra remote project NAME --to /absolute/path; Hydra never overwrites one", NULL);
}

/* ---- Placing the checkout ---- */
/* $1 path, $2 branch, $3 commit, $4 origin or empty, $5 clone or send (the
 * bundle is then stdin). */
static const char place_script[] =
    "set -eu; " HOST_GIT "GIT_LFS_SKIP_SMUDGE=1; "
    "parent=$(dirname \"$1\"); mkdir -p \"$parent\"; work=$(mktemp -d \"$parent/.hydra-project.XXXXXX\"); "
    "trap \"exit 129\" HUP INT TERM PIPE; trap 'rm -rf \"$work\"' EXIT; "
    "if [ \"$5\" = clone ]; then git clone -q -b \"$2\" -- \"$4\" \"$work/repo\" </dev/null; else export GIT_LFS_SKIP_SMUDGE; cat > \"$work/source.bundle\"; "
    "git clone -q -b \"$2\" -- \"$work/source.bundle\" \"$work/repo\"; git -C \"$work/repo\" remote remove origin; "
    "if [ -n \"$4\" ]; then git -C \"$work/repo\" remote add origin \"$4\"; fi; fi; "
    "if [ \"$(git -C \"$work/repo\" rev-parse HEAD)\" = \"$3\" ]; then :; else echo \"the branch moved to another commit\" >&2; exit 1; fi; "
    "if [ -e \"$1\" ] || [ -L \"$1\" ]; then echo exists; exit 0; fi; "
    "mv \"$work/repo\" \"$1\"; echo placed";
static json_object *outcome_unknown(struct setup_ctx *ctx) {
    if (setup_state_step(ctx, "project", "outcome_unknown", NULL)) return state_error(ctx);
    return setup_error(ctx, "outcome_unknown", "the project may have been put on the host but the result was lost",
                       "rerun hydra remote project NAME; it looks at the recorded path first", NULL);
}
static json_object *failed(struct setup_ctx *ctx, json_object *error) {
    if (!setup_state_step(ctx, "project", "failed", NULL)) return error;
    json_object_put(error);
    return state_error(ctx);
}
/* The last line Git or the shell wrote on the host. */
static json_object *place_failed(struct setup_ctx *ctx, const char *err) {
    char reason[400], message[480];
    f_ssh_reason(err, reason, sizeof(reason));
    snprintf(message, sizeof(message), "the project was not put on the host%s%s", reason[0] ? ": " : "", reason);
    return failed(ctx, setup_error(ctx, "project_failed", message, "nothing is left at the path; fix the cause, then rerun hydra remote project NAME", NULL));
}
static json_object *place(struct setup_ctx *ctx, const struct project *p, const struct bundle *b) {
    const char *const args[] = {p->path, p->branch, p->commit, p->origin, p->clone ? "clone" : "send", NULL};
    struct f_capture cap = {0}; json_object *result; char summary[F_PATH + 64];
    snprintf(summary, sizeof(summary), "putting the project at %s", p->path);
    /* Persisted before the host changes; a resume only looks at the path. */
    if (setup_state_step(ctx, "project", "in_progress", detail_json(p, summary))) return state_error(ctx);
    if (host_script(ctx, place_script, args, b->bytes, b->size, PROJECT_PLACE_SECONDS, &cap)) result = outcome_unknown(ctx);
    else if (!cap.status && !strcmp(cap.out, "placed\n")) result = finished(ctx, p, "");
    else if (!cap.status && !strcmp(cap.out, "exists\n")) result = failed(ctx, path_taken(ctx, p));
    else if (!cap.status || cap.status == 255 || cap.timeout || cap.cancelled || f_stopped) result = outcome_unknown(ctx);
    else result = place_failed(ctx, cap.err);
    f_capture_free(&cap);
    return result;
}

/* ---- Step ---- */
static json_object *gate(struct setup_ctx *ctx, const struct project *p, const char *approve) {
    const char *const argv[] = {"project", ctx->name, "--from", p->top, "--to", p->path, NULL};
    bool placed = !strcmp(setup_state_status(ctx, "project"), "done");
    json_object *plan = plan_json(ctx, p), *result; const char *code;
    /* A plan not approved yet is found again by a rerun; an earlier project
     * stays the recorded one until another is approved. */
    if (!placed && setup_state_step(ctx, "project", "pending", detail_json(p, "waiting for approval"))) { json_object_put(plan); return state_error(ctx); }
    result = setup_plan_gate(ctx, "project", plan, approve, argv);
    json_object_put(plan);
    code = f_string(f_field(result, "error"), "code");
    if (placed) (void)setup_state_step(ctx, "project", "done", NULL);
    else if (code && !strcmp(code, "approval_declined"))
        (void)setup_state_step(ctx, "project", "skipped", detail_json(p, "not put on the host; hydra remote project does it later"));
    return result;
}
static json_object *plan_and_place(struct setup_ctx *ctx, struct project *p, const char *approve) {
    json_object *error = NULL; struct bundle b = {0};
    switch (probe_path(ctx, p, &error)) {
    case PATH_UNKNOWN: return error;
    case PATH_COMMIT: return finished(ctx, p, "already has this commit");
    case PATH_ORIGIN: return finished(ctx, p, "is already a checkout of this repository, without your latest commit");
    case PATH_OTHER: return path_taken(ctx, p);
    case PATH_ABSENT: break;
    }
    p->clone = host_reads_origin(ctx, p);
    if (!p->clone) error = make_bundle(ctx, p, &b);
    if (!error) error = gate(ctx, p, approve);
    if (!error) error = place(ctx, p, &b);
    free(b.bytes);
    return error;
}
/* An interrupted attempt: the path holds the commit, or nothing was placed. */
static json_object *reconcile(struct setup_ctx *ctx) {
    json_object *detail = setup_state_detail(ctx, "project"), *error = NULL; struct project p; const char *origin = f_string(detail, "origin");
    memset(&p, 0, sizeof(p));
    if (f_copy(p.top, sizeof(p.top), f_string(detail, "repository")) || f_copy(p.path, sizeof(p.path), f_string(detail, "path")) ||
        f_copy(p.branch, sizeof(p.branch), f_string(detail, "branch")) || f_copy(p.commit, sizeof(p.commit), f_string(detail, "commit")) ||
        (origin && f_copy(p.origin, sizeof(p.origin), origin)))
        return setup_error(ctx, "state_invalid", "the interrupted project record is incomplete", "preserve $HYDRA_HOME/fleet/setup/NAME.json for inspection", NULL);
    switch (probe_path(ctx, &p, &error)) {
    case PATH_UNKNOWN: json_object_put(error); return outcome_unknown(ctx);
    case PATH_COMMIT: return finished(ctx, &p, "");
    case PATH_ABSENT: return failed(ctx, setup_error(ctx, "project_failed", "the interrupted attempt put nothing on the host",
                                                     "rerun hydra remote project NAME to review and approve a fresh plan", NULL));
    default: return failed(ctx, path_taken(ctx, &p));
    }
}
static bool unfinished(const char *status) { return !strcmp(status, "in_progress") || !strcmp(status, "outcome_unknown"); }
json_object *setup_step_project(struct setup_ctx *ctx, const char *from, const char *to, const char *approve) {
    json_object *detail = setup_state_detail(ctx, "project"), *error; struct project p;
    const char *status = setup_state_status(ctx, "project"), *alias = setup_state_status(ctx, "alias");
    if (strcmp(alias, "done") && strcmp(alias, "skipped"))
        return setup_error(ctx, "prerequisite_missing", "the host is not set up yet", "finish hydra remote setup NAME first", NULL);
    if (unfinished(status)) return reconcile(ctx);
    /* Without options, a project still waiting is the one meant. */
    if (!from && strcmp(status, "done") && strcmp(status, "skipped") && f_string(detail, "repository")) {
        from = f_string(detail, "repository");
        if (!to) to = f_string(detail, "path");
    }
    if ((error = read_project(ctx, from ? from : ".", &p)) || (error = choose_path(ctx, to, &p))) return error;
    return plan_and_place(ctx, &p, approve);
}
/* The answer "leave the host without it" for a project that still waits; one
 * already there, or an attempt whose outcome is unknown, stays as recorded. */
json_object *setup_project_skip(struct setup_ctx *ctx) {
    const char *status = setup_state_status(ctx, "project");
    if (setup_project_recorded(ctx) && strcmp(status, "done") && !unfinished(status) &&
        setup_state_step(ctx, "project", "skipped", NULL)) return state_error(ctx);
    return f_success(ctx->command, json_object_new_object());
}
json_object *setup_project_select(struct setup_ctx *ctx, const char *from) {
    const char *status = setup_state_status(ctx, "project"), *known = f_string(setup_state_detail(ctx, "project"), "repository");
    json_object *detail, *error; struct project p;
    if ((error = read_project(ctx, from, &p))) return error;
    if (unfinished(status) || (known && !strcmp(known, p.top) && strcmp(status, "skipped"))) return NULL;
    detail = json_object_new_object();
    f_string_add(detail, "repository", p.top); f_string_add(detail, "summary", p.top);
    return setup_state_step(ctx, "project", "pending", detail) ? state_error(ctx) : NULL;
}
bool setup_project_recorded(struct setup_ctx *ctx) { return f_field(f_field(ctx->state, "steps"), "project") != NULL; }
json_object *setup_project_offer(struct setup_ctx *ctx) {
    struct project p; json_object *result = read_project(ctx, ".", &p); const char *code;
    if (result) { json_object_put(result); return NULL; }
    fprintf(stderr, "... checking whether this repository can go to %s too\n", ctx->name);
    result = setup_step_project(ctx, p.top, NULL, NULL);
    code = f_string(f_field(result, "error"), "code");
    if (code && strcmp(code, "approval_declined") && setup_project_recorded(ctx)) return result;
    if (code && strcmp(code, "approval_declined")) {
        fputs("note: this repository was not put on the host: ", stderr);
        setup_print_safe(f_string(f_field(result, "error"), "message")); fputc('\n', stderr);
    }
    json_object_put(result);
    return NULL;
}
json_object *setup_project_json(struct setup_ctx *ctx) {
    static const char *const keys[] = {"repository", "path", "branch", "commit"};
    json_object *detail = setup_state_detail(ctx, "project"), *out; size_t i;
    if (strcmp(setup_state_status(ctx, "project"), "done")) return NULL;
    out = json_object_new_object();
    for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) f_string_add(out, keys[i], f_string(detail, keys[i]));
    json_object_object_add(out, "hydra_config", json_object_new_boolean(json_object_get_boolean(f_field(detail, "hydra_config"))));
    return out;
}
