#define _XOPEN_SOURCE 700
#include "fleet/admission/admission.h"
#include "fleet/claims/claims.h"
#include "fleet/gate/gate.h"
#include "fleet/state/locks.h"
#include "fleet/state/project.h"
#include "fleet/state/stage.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define NOT_ADMITTED 125
#define OUTPUT_KEPT 1048576

/* The gate of a head, and what its worktree holds now. */
struct gate { struct subject subject; const char *name; char directory[F_PATH], commit[GATE_DIGEST], content[GATE_DIGEST]; };
static bool lock_named(const struct subject *subject, const char *name, char lock[256]) { return !f_format(lock, 256, "gate_%s_%s", subject->head.id, name); }
bool gate_hold(const struct subject *subject, const char *name, const char *operation) {
    const struct f_caller *by = &subject->by; char lock[256];
    if (!plain_name(name)) return f_say_no(by, "invalid_input", "use letters, digits, ., _ and -", "invalid name '%s'", name);
    if (!lock_named(subject, name, lock)) return f_say_failed(by);
    return f_lock(lock, operation) || f_say_no(by, "busy", "wait until its run has ended", "the gate '%s' of '%s' is in use", name, subject->branch);
}
void gate_let_go(const struct subject *subject, const char *name) {
    char lock[256];
    if (lock_named(subject, name, lock)) f_unlock(lock);
}
static bool gate_open(struct gate *gate, const char *branch, const char *operation) {
    if (!gate->name) return f_say_no(&gate->subject.by, "invalid_input", "pass --name <name>", "a gate needs a name");
    if (!subject_load(&gate->subject, branch)) return false;
    if (f_format(gate->directory, F_PATH, "%s/gates/%s", gate->subject.head.directory, gate->name)) return f_say_failed(&gate->subject.by);
    return gate_hold(&gate->subject, gate->name, operation);
}
static bool gate_look(struct gate *gate) {
    char *commit = git_answer(gate->subject.worktree, (const char *const[]){"rev-parse", "HEAD", NULL}); bool good = commit && !f_copy(gate->commit, sizeof(gate->commit), commit);
    free(commit);
    return (good && worktree_digest(gate->subject.worktree, gate->content)) || f_say_no(&gate->subject.by, "git_failed", "run git status in its worktree", "Git could not say what the worktree of '%s' holds", gate->subject.branch);
}

/* --- run --- */

/* Its output goes straight into files, so a process that it leaves behind does
 * not hold up the gate. */
static int output(const struct f_stage *stage, const char *name) {
    char path[F_PATH];
    return f_path(path, sizeof(path), stage->path, name) ? -1 : open(path, O_RDWR | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0600);
}
static int run_command(const struct gate *gate, char **words, int out, int errors) {
    pid_t pid = fork(); int status, error;
    if (!pid) {
        if (dup2(out, STDOUT_FILENO) < 0 || dup2(errors, STDERR_FILENO) < 0) _exit(126);
        if (chdir(gate->subject.worktree) || setenv("PWD", gate->subject.worktree, 1)) { fprintf(stderr, "hydra gate: %s: %s\n", gate->subject.worktree, strerror(errno)); _exit(1); }
        execvp(words[0], words);
        error = errno;
        fprintf(stderr, "hydra gate: %s: %s\n", words[0], strerror(error));
        (void)fflush(stderr);
        _exit(error == ENOENT ? 127 : 126);
    }
    if (pid < 0) return 126;
    while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) return 126;
    return f_exit_code(status);
}
/* The answer says why there is no place on this computer. */
static int not_admitted(const char *answer, int errors) {
    char *why = f_read(answer, 65536); const char *text = why ? why : "Invalid admission binding\n";
    (void)!f_write_all(errors, text, strlen(text));
    free(why);
    return NOT_ADMITTED;
}
static int run_admitted(const struct gate *gate, const struct f_stage *stage, const char *run, char **words, int out, int errors) {
    struct admission_owner owner; char taken[F_PATH], given[F_PATH]; int status;
    if (f_path(taken, sizeof(taken), stage->path, "admission.json") || f_path(given, sizeof(given), stage->path, "admission-release.json") || !admission_bind(&owner, run, gate->subject.head.project)) return not_admitted("", errors);
    if ((status = admission_owner_take_recorded(&owner, taken))) return status == NOT_ADMITTED ? not_admitted(taken, errors) : status;
    status = run_command(gate, words, out, errors);
    admission_owner_end_recorded(&owner, true, given);
    return status;
}
static void put_words(struct f_stage *stage, char **words) {
    struct hydra_text text = {0}; char *lines;
    for (; *words; words++) { hydra_text_add(&text, *words); hydra_text_add(&text, "\n"); }
    if ((lines = hydra_text_take(&text))) f_stage_put_text(stage, "argv", lines, ""); else stage->failed = true;
    free(lines);
}
static void cut(struct f_stage *stage, int file) {
    struct stat info;
    if (fstat(file, &info) || (info.st_size > OUTPUT_KEPT && ftruncate(file, OUTPUT_KEPT))) stage->failed = true;
    (void)close(file);
}
/* An approval is of the run before. */
static bool make_latest(const struct gate *gate, const char *run, int status) {
    static const char *const approval[] = {"approved-by", "approved-at", "approval-reason"}; char path[F_PATH]; bool good = true;
    for (size_t i = 0; good && i < sizeof(approval) / sizeof(*approval); i++) good = !f_path(path, sizeof(path), gate->directory, approval[i]) && (!unlink(path) || errno == ENOENT);
    return good && f_record_put(gate->directory, "latest-run", run) && f_record_put(gate->directory, "latest-head-commit", gate->commit) &&
        f_record_put(gate->directory, "latest-worktree-hash", gate->content) && f_record_put_number(gate->directory, "latest-status", status);
}
static bool run_recorded(const struct gate *gate, char **words, char run[64], int *status) {
    char runs[F_PATH], path[F_PATH], number[16]; struct f_stage stage; int out, errors;
    if (f_path(runs, sizeof(runs), gate->directory, "runs") || f_mkdirs(runs) || !f_id_new("run_", gate->name, run) || f_path(path, sizeof(path), runs, run)) return false;
    stage = f_stage_open(runs, "run");
    if (stage.failed) return false;
    out = output(&stage, "stdout"); errors = output(&stage, "stderr");
    if (out < 0 || errors < 0) stage.failed = true; else *status = run_admitted(gate, &stage, run, words, out, errors);
    cut(&stage, out); cut(&stage, errors);
    put_words(&stage, words); f_stage_put(&stage, "run-id", run);
    if (f_format(number, sizeof(number), "%d", *status)) stage.failed = true; else f_stage_put(&stage, "status", number);
    f_stage_put(&stage, "head-commit", gate->commit); f_stage_put(&stage, "worktree-hash", gate->content); f_stage_put_time(&stage, "completed-at", time(NULL));
    return f_stage_publish(&stage, path) && make_latest(gate, run, *status);
}
static bool words_ok(const struct f_caller *by, char **words) {
    if (!*words) return f_say_no(by, "invalid_input", "run hydra gate run <head> --name <name> -- <command>", "gate name and command are required");
    /* The record has a line for each. */
    for (; *words; words++) if (strchr(*words, '\n')) return f_say_no(by, "invalid_input", "put a multi-line command in a script", "a gate argument cannot contain a newline");
    return true;
}
static int run(struct gate *gate, int argc, char **argv) {
    const struct f_option options[] = {{.name = "--name", .text = &gate->name}, {.name = NULL}}; int used = 0, status = 1; char id[64]; char **words; bool done;
    if (!f_options_until(&gate->subject.by, options, argc - 2, argv + 2, &used)) return 1;
    words = argv + 2 + used + (2 + used < argc);
    if (!words_ok(&gate->subject.by, words) || !gate_open(gate, argv[1], "parallel verification gate")) return 1;
    done = gate_look(gate);
    if (done) done = run_recorded(gate, words, id, &status) || f_say_failed(&gate->subject.by);
    gate_let_go(&gate->subject, gate->name);
    if (!done) return 1;
    if (status) fprintf(stderr, "Gate %s failed with exit %d\n", gate->name, status); else printf("Gate %s passed: %s\n", gate->name, id);
    return status;
}

/* --- approve --- */

/* Its latest run passed on what the worktree holds now. */
static bool passed(const struct gate *gate) {
    return f_record_is(gate->directory, "latest-status", "0") && f_record_is(gate->directory, "latest-head-commit", gate->commit) && f_record_is(gate->directory, "latest-worktree-hash", gate->content);
}
bool gate_approved(const struct subject *subject, const char *name) {
    struct gate gate = {.subject = *subject, .name = name};
    return !f_format(gate.directory, F_PATH, "%s/gates/%s", subject->head.directory, name) && f_record_has(gate.directory, "approved-by") && gate_look(&gate) && passed(&gate);
}
static bool approved(struct gate *gate, const char *actor, const char *reason) {
    if (!gate_look(gate)) return false;
    if (!passed(gate)) return f_say_no(&gate->subject.by, "precondition_failed", "run the named gate successfully, then approve it explicitly", "only a successful verification gate can be approved");
    return (f_record_put(gate->directory, "approval-reason", reason) && f_record_put_number(gate->directory, "approved-at", (int64_t)time(NULL)) && f_record_put(gate->directory, "approved-by", actor)) || f_say_failed(&gate->subject.by);
}
static int approve(struct gate *gate, int argc, char **argv) {
    const char *actor = "", *reason = ""; bool done; const struct f_caller *by = &gate->subject.by;
    const struct f_option options[] = {{.name = "--name", .text = &gate->name}, {.name = "--by", .text = &actor}, {.name = "--reason", .text = &reason}, {.name = NULL}};
    if (!f_options(by, options, argc - 2, argv + 2)) return 1;
    if (!*actor || strpbrk(actor, "\t\r\n") || strpbrk(reason, "\t\r\n")) return f_say_no(by, "invalid_input", "pass --by <actor>, and texts of one line without tabs", "an approval says who gives it") ? 0 : 1;
    if (!gate_open(gate, argv[1], "parallel gate approval")) return 1;
    done = approved(gate, actor, reason);
    gate_let_go(&gate->subject, gate->name);
    if (done) printf("Gate %s approved by %s\n", gate->name, actor);
    return done ? 0 : 1;
}

/* --- status --- */

enum { RUN, STATUS, ACTOR, WHEN, FIELDS };
static bool say_gate(const char *gates, const char *name, bool json, bool first) {
    static const char *const files[FIELDS] = {"latest-run", "latest-status", "approved-by", "approved-at"}; char *fields[FIELDS], path[F_PATH]; bool read = !f_path(path, sizeof(path), gates, name);
    if (!read) return false;
    for (size_t i = 0; i < FIELDS; i++) read = (fields[i] = f_record_text(path, files[i])) && read;
    if (read && json) {
        printf("%s{\"name\":", first ? "" : ","); f_print_json(name); fputs(",\"run_id\":", stdout); f_print_json(fields[RUN]);
        printf(",\"exit_code\":%s,\"approved_by\":", *fields[STATUS] && strspn(fields[STATUS], "0123456789") == strlen(fields[STATUS]) ? fields[STATUS] : "null"); f_print_json(fields[ACTOR]);
        fputs(",\"approved_at\":", stdout); f_print_json(fields[WHEN]); putchar('}');
    } else if (read) printf("%s\t%s\t%s\t%s\t%s\n", name, fields[RUN], fields[STATUS], fields[ACTOR], fields[WHEN]);
    for (size_t i = 0; i < FIELDS; i++) free(fields[i]);
    return read;
}
static int status(struct gate *gate, int argc, char **argv) {
    struct subject *subject = &gate->subject; char gates[F_PATH]; struct f_names names; bool good, any = false;
    f_caller_json(&subject->by, &argc, argv);
    subject->by.command = "gate status";
    if (argc != 2) return f_refuse_argument(subject->by.json, "gate", argv[2], "run hydra gate status <head> --json");
    if (!subject_load(subject, argv[1])) return 1;
    good = !f_path(gates, sizeof(gates), subject->head.directory, "gates") && f_names_load(&names, gates, "");
    if (!good) return f_say_no(&subject->by, "unavailable", "verify durable state with hydra state verify", "gate status could not be read for %s", subject->branch) ? 0 : 1;
    if (subject->by.json) { fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"gate status\",\"data\":{\"branch\":", stdout); f_print_json(subject->branch); fputs(",\"gates\":[", stdout); }
    for (size_t i = 0; i < names.count; i++) if (f_record_directory(gates, names.names[i])) any = say_gate(gates, names.names[i], subject->by.json, !any) || any;
    if (subject->by.json) puts("]}}"); else if (!any) printf("No gates recorded for %s\n", subject->branch);
    f_names_free(&names);
    return 0;
}
int gate_command(int argc, char **argv) {
    struct gate gate = {.subject = {.by = {.command = "gate", .json = f_json_requested(argc, argv)}}};
    if (!subject_words(&gate.subject, argc, argv, "run hydra gate run|approve|status <head>")) return 1;
    if (!strcmp(argv[0], "run")) return run(&gate, argc, argv);
    if (!strcmp(argv[0], "approve")) return approve(&gate, argc, argv);
    if (!strcmp(argv[0], "status")) return status(&gate, argc, argv);
    return f_say_no(&gate.subject.by, "invalid_input", "use run, approve, or status", "unknown action '%s'", argv[0]) ? 0 : 1;
}
