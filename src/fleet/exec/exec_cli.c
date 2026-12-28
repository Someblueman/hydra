#define _XOPEN_SOURCE 700
#include "fleet/exec/exec.h"
#include "fleet/head/helper.h"
#include "fleet/state/locks.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/state/trust.h"
#include "fleet/support/answer.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define STOPPED 143
#define PREFLIGHT_SECONDS 300

/* What the user asked for. */
struct wish {
    struct exec_choice choice;
    const char *profile, *prompt, *conversation, *result, *capabilities, *shell;
    int64_t jobs, timeout;
    bool exit_code, retain, unattended, shell_allowed;
    char prompt_path[F_PATH], fleet[F_PATH], **words;
};
static bool no(const struct f_caller *caller, const char *recovery, const char *message) { return f_say_no(caller, "invalid_input", recovery, "%s", message); }

/* --- options --- */

/* Options end at "--" or at the first word of the command. --branch may come
 * more than once, so its values are kept here. */
static int options_end(struct wish *wish, const struct f_option *options, int argc, char **argv) {
    int at = 0;
    while (at < argc && *argv[at] == '-' && strcmp(argv[at], "--")) {
        const struct f_option *option = options;
        while (option->name && strcmp(option->name, argv[at])) option++;
        if (!option->name) return argc;
        if (!strcmp(option->name, "--branch") && at + 1 < argc) wish->choice.branches[wish->choice.count++] = argv[at + 1];
        at += option->flag ? 1 : 2;
    }
    return at < argc ? at : argc;
}
/* --json after the command's first word is the command's own. */
static bool wish_read(struct f_caller *caller, struct wish *wish, int argc, char **argv) {
    const char *branch = NULL; bool json = false; int end, used;
    const struct f_option options[] = {
        {.name = "--branch", .text = &branch}, {.name = "--group", .text = &wish->choice.group}, {.name = "--all", .flag = &wish->choice.all},
        {.name = "--jobs", .number = &wish->jobs, .least = 1, .most = 16}, {.name = "--timeout", .number = &wish->timeout, .most = 999999999},
        {.name = "--json", .flag = &json}, {.name = "--exit-code", .flag = &wish->exit_code}, {.name = "--profile", .text = &wish->profile},
        {.name = "--prompt-file", .text = &wish->prompt}, {.name = "--resume-run", .text = &wish->conversation}, {.name = "--result-file", .text = &wish->result},
        {.name = "--require", .text = &wish->capabilities}, {.name = "--retain-raw", .flag = &wish->retain}, {.name = "--unattended", .flag = &wish->unattended},
        {.name = "--shell", .text = &wish->shell}, {.name = "--allow-shell", .flag = &wish->shell_allowed}, {.name = NULL}};
    wish->jobs = 4; wish->timeout = 300;
    if (!(wish->choice.branches = calloc((size_t)argc + 1, sizeof(char *)))) return false;
    end = options_end(wish, options, argc, argv);
    if (!f_options_until(caller, options, end, argv, &used)) return false;
    caller->json = json;
    wish->words = argv + end + (end < argc && !strcmp(argv[end], "--"));
    return true;
}

/* --- what is run --- */

/* Asks whether the agent can do it, before anything is recorded. */
static bool agent_ready(const struct f_caller *caller, struct wish *wish) {
    char *argv[] = {wish->fleet, (char *)"agent-run", (char *)"preflight", (char *)wish->profile, wish->prompt_path, (char *)(wish->capabilities ? wish->capabilities : ""), NULL}; char here[F_PATH]; struct f_capture cap = {0}; bool ready;
    if (*wish->words || wish->shell || !wish->prompt) return no(caller, "use hydra agent contract <profile>", "profile execution requires --prompt-file and no command argv");
    if (*wish->prompt == '/' ? f_copy(wish->prompt_path, F_PATH, wish->prompt) : !getcwd(here, sizeof(here)) || f_path(wish->prompt_path, F_PATH, here, wish->prompt)) return no(caller, "pass an existing file", "the path of the prompt is too long");
    if (!helper_find("hydra-fleet", "HYDRA_FLEET_BIN", wish->fleet)) return f_say_no(caller, "missing_dependency", "install the latest release, or in a checkout run make build-fleet with a C compiler, JSON-C development files and pkg-config", "the hydra-fleet executable is unavailable");
    ready = !f_run(argv, NULL, 0, PREFLIGHT_SECONDS, &cap) && !cap.status;
    if (!ready && cap.err) fputs(cap.err, stderr);
    f_capture_free(&cap);
    return ready || f_say_no(caller, "capability_unavailable", "inspect hydra agent probe <profile> and required capabilities", "profile preflight failed");
}
static bool shell_ready(const struct f_caller *caller, struct wish *wish) {
    static char *words[] = {(char *)"sh", (char *)"-c", NULL, NULL}; char root[F_PATH];
    if (*wish->words) return no(caller, "choose argv mode or shell-string mode", "--shell cannot be combined with argv after --");
    if (!wish->shell_allowed || !f_project_checkout(root) || !f_project_trusted(root))
        return f_say_no(caller, "trust_required", "review config, run hydra init --trust, and pass --allow-shell", "shell execution requires --allow-shell and currently trusted project configuration");
    words[2] = (char *)wish->shell;
    wish->words = words;
    return true;
}
static bool work_ready(const struct f_caller *caller, struct wish *wish) {
    if (wish->profile) return agent_ready(caller, wish);
    if (wish->prompt || wish->conversation || wish->result || wish->capabilities || wish->retain || wish->unattended) return no(caller, "use hydra exec --profile <name> --prompt-file <file>", "agent options require --profile");
    if (wish->shell) return shell_ready(caller, wish);
    return *wish->words || no(caller, "place the command after --", "command argv is required");
}
static bool heads_ready(const struct f_caller *caller, const struct wish *wish, struct exec_run *run) {
    if ((wish->choice.count > 0) + (wish->choice.group != NULL) + wish->choice.all > 1) return no(caller, "choose exactly one selection mode", "--branch, --group, and --all are mutually exclusive selection modes");
    if (!f_project_id(run->project)) return f_say_no(caller, "not_initialized", "run hydra init", "Hydra project identity is unavailable");
    if (!exec_choose(run, &wish->choice)) return f_say_no(caller, "selection_failed", "inspect with hydra list", "No executable head selection was resolved");
    return run->count == 1 || (!wish->exit_code && !wish->profile) || no(caller, "use --branch <head>", "--exit-code and --profile require exactly one selected head");
}
static bool run_ready(const struct f_caller *caller, const struct wish *wish, struct exec_run *run) {
    const char *most = getenv("HYDRA_EXEC_MAX_BYTES"); char seed[96];
    if (!most || !*most) most = "1048576";
    if (strspn(most, "0123456789") != strlen(most) || strlen(most) > 12) return no(caller, "unset it for 1 MiB", "HYDRA_EXEC_MAX_BYTES must be a number of bytes");
    run->most = strtoll(most, NULL, 10); run->jobs = wish->jobs; run->timeout = wish->timeout; run->agent = wish->profile != NULL; run->argv = wish->words;
    return (!f_format(seed, sizeof(seed), "%s|exec", run->project) && f_id_new("run_", seed, run->id) &&
        !f_format(run->directory, F_PATH, "%s/projects/%s/exec/%s", f_state_root(), run->project, run->id) && !f_mkdirs(run->directory)) || f_say_failed(caller);
}

/* --- running it --- */

/* Two agents must not work in one head at once. */
static bool run_agent(const struct wish *wish, struct exec_run *run, bool *stopped) {
    const struct exec_head *head = run->heads; char lock[160], record[F_PATH], seconds[24]; const char *none = "";
    const char *argv[] = {wish->fleet, "agent-run", "run", wish->profile, wish->prompt_path, record, run->project, head->head.id, head->instance, wish->conversation ? wish->conversation : none,
        wish->result ? wish->result : none, seconds, wish->capabilities ? wish->capabilities : none, wish->retain ? "1" : "0", wish->unattended ? "1" : "0", NULL};
    bool ready = !f_path(record, sizeof(record), run->directory, head->head.id) && !f_format(seconds, sizeof(seconds), "%lld", (long long)run->timeout) &&
        !f_format(lock, sizeof(lock), "agent_%s_%s", run->project, head->head.id) && f_lock(lock, "supervise headless agent");
    if (!ready) return false;
    run->argv = (char **)argv;
    *stopped = !exec_run_all(run);
    f_unlock(lock);
    return true;
}
/* The control centre and other programs read the ID while the command runs. The
 * document is whole only at the end. */
static void say_start(const struct f_caller *caller, const struct exec_run *run) {
    if (!caller->json) return;
    printf("{\"schema_version\":1,\"ok\":true,\"command\":\"exec\",\"data\":{\"run_id\":\"%s\",\"results\":[", run->id);
    (void)fflush(stdout);
}

/* --- what came of it --- */

char *exec_output(FILE *from) {
    size_t size = 65536, length = 0, count, kept = 0; char *text = malloc(size + 1);
    while (text && (count = fread(text + length, 1, size - length, from))) {
        char *larger;
        if ((length += count) < size) continue;
        if (!(larger = realloc(text, (size *= 2) + 1))) { free(text); return NULL; }
        text = larger;
    }
    if (!text) return NULL;
    for (size_t i = 0; i < length; i++) if (text[i]) text[kept++] = text[i];
    while (kept && text[kept - 1] == '\n') kept--;
    text[kept] = '\0';
    return text;
}
static char *kept_output(const char *record, const char *name) {
    char path[F_PATH]; FILE *file = f_path(path, sizeof(path), record, name) ? NULL : fopen(path, "r"); char *text = file ? exec_output(file) : NULL;
    if (file) (void)fclose(file);
    return text ? text : calloc(1, 1);
}
static void say_lines(FILE *to, const char *name, const char *text) {
    while (*text) {
        size_t length = strcspn(text, "\n");
        fprintf(to, "    %s: %.*s\n", name, (int)length, text);
        text += length + (text[length] == '\n');
    }
}
/* What has no status was lost with the process that looked after it. */
static int say_result(const struct f_caller *caller, const struct exec_run *run, size_t at) {
    const struct exec_head *head = &run->heads[at]; char record[F_PATH]; char *out, *err; int status = 1;
    if (f_path(record, sizeof(record), run->directory, head->head.id)) return 1;
    if (f_record_has(record, "status")) status = (int)f_record_number(record, "status");
    out = kept_output(record, "stdout"); err = kept_output(record, "stderr");
    if (caller->json) {
        if (at) putchar(',');
        fputs("{\"branch\":", stdout); f_print_json(head->branch);
        printf(",\"head_id\":\"%s\",\"exit_code\":%d,\"stdout\":", head->head.id, status);
        f_print_json(out ? out : ""); fputs(",\"stderr\":", stdout); f_print_json(err ? err : ""); putchar('}');
    } else {
        printf("  %s: exit %d\n", head->branch, status);
        if (out) say_lines(stdout, "stdout", out);
        (void)fflush(stdout);
        if (err) say_lines(stderr, "stderr", err);
    }
    free(out); free(err);
    return status;
}
static int say_results(const struct f_caller *caller, const struct wish *wish, const struct exec_run *run) {
    int status = 0, failed = 0;
    if (!caller->json) printf("Exec run %s\n", run->id);
    for (size_t i = 0; i < run->count; i++) if ((status = say_result(caller, run, i))) failed = 1;
    if (caller->json) puts("]}}");
    return wish->exit_code ? status : failed;
}

static int run_wish(const struct f_caller *caller, struct wish *wish, struct exec_run *run) {
    bool stopped = false;
    if (!work_ready(caller, wish) || !heads_ready(caller, wish, run) || !run_ready(caller, wish, run)) return 1;
    say_start(caller, run);
    if (!run->agent) stopped = !exec_run_all(run);
    else if (!run_agent(wish, run, &stopped)) return 1;
    return stopped ? STOPPED : say_results(caller, wish, run);
}
int exec_command(int argc, char **argv) {
    struct f_caller caller = {.command = "exec", .json = f_json_requested(argc, argv)}; struct wish wish = {.profile = NULL}; struct exec_run run = {.count = 0}; int status;
    status = wish_read(&caller, &wish, argc, argv) ? run_wish(&caller, &wish, &run) : 1;
    /* One that was refused is behind the ones that count. */
    for (size_t i = 0; run.heads && i <= run.count; i++) free(run.heads[i].branch);
    free(run.heads); free(wish.choice.branches);
    return status;
}
