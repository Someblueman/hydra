#include "fleet/centre/centre.h"
#include "fleet/agent/agent.h"
#include "fleet/approval/approval.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>

/* A provider's output is there only while its step runs, unless the user asked
 * to keep it. Then the step's result is shown in its place. */

/* Colours stay, which the control centre shows; it makes every other escape
 * sequence harmless. The other control characters go. */
static void print_clean(const char *text, size_t length) {
    for (size_t i = 0; i < length; i++) {
        unsigned char byte = (unsigned char)text[i];
        if (byte == '\t' || byte == '\n' || byte == '\r' || byte == '\033' || (byte >= 32 && byte != 127)) putchar(byte);
    }
}
/* The last lines among the last bytes of a file, from the start of a line, so
 * that a cut is never inside a character or an escape sequence. */
static void print_end(const char *path, size_t bytes, size_t lines) {
    char *text = malloc(bytes); const char *from = text, *end; FILE *file = text ? fopen(path, "r") : NULL; size_t count; bool cut;
    if (!file) { free(text); return; }
    cut = !fseek(file, 0, SEEK_END) && ftell(file) > (long)bytes;
    if (!cut || fseek(file, -(long)bytes, SEEK_END)) rewind(file);
    end = text + (count = fread(text, 1, bytes, file));
    (void)fclose(file);
    if (cut && count) from = (from = memchr(text, '\n', count)) ? from + 1 : end;
    for (const char *at = end; at > from; at--) if (at[-1] == '\n' && at != end && !--lines) { from = at; break; }
    print_clean(from, (size_t)(end - from));
    if (end > from && end[-1] != '\n') putchar('\n');
    free(text);
}

/* --- the step --- */

struct shown { char run[F_PATH], step[256], kind[64], profile[65], attempt[F_PATH], state[64], result[256]; long long attempts; int64_t started; bool agent; };

static bool positive(const char *text) { return *text >= '1' && *text <= '9' && strspn(text, "0123456789") == strlen(text); }
/* Takes the step when it was tried and started after the one that is shown; of
 * two that started in the same second the one that comes later in the run. */
static void step_consider(struct shown *shown, const char *run, const struct graph_step *step) {
    char directory[F_PATH], attempts[32]; int64_t started;
    if (f_format(directory, sizeof(directory), "%s/steps/%s", run, step->field[GRAPH_ID])) return;
    f_record_copy(directory, "attempts", attempts, sizeof(attempts)); started = f_record_number(directory, "started-at");
    if (!positive(attempts) || (*shown->run && (started < shown->started || (started == shown->started && strcmp(shown->run, run))))) return;
    if (f_format(shown->attempt, sizeof(shown->attempt), "%s/attempt-%s", directory, attempts) || f_copy(shown->step, sizeof(shown->step), step->field[GRAPH_ID]) || f_copy(shown->kind, sizeof(shown->kind), step->field[GRAPH_KIND]) || f_copy(shown->profile, sizeof(shown->profile), step->field[GRAPH_PROFILE]) || f_copy(shown->run, sizeof(shown->run), run)) { *shown->run = '\0'; return; }
    f_record_copy(directory, "state", shown->state, sizeof(shown->state));
    shown->attempts = strtoll(attempts, NULL, 10); shown->started = started; shown->agent = *shown->profile && strcmp(shown->profile, "-");
}
static bool step_find(struct shown *shown, const char *runs, const char *branch) {
    struct f_names names; char run[F_PATH]; struct graph graph;
    *shown = (struct shown){.result = "-"};
    if (!f_names_load(&names, runs, "run_")) { f_names_free(&names); return false; }
    for (size_t i = 0; i < names.count; i++) {
        if (f_path(run, sizeof(run), runs, names.names[i])) continue;
        if (graph_load(&graph, run)) for (size_t at = 0; at < graph.count; at++)
            if (strcmp(graph.steps[at].field[GRAPH_KIND], "spawn") && !strcmp(graph.steps[at].field[GRAPH_HEAD], branch)) step_consider(shown, run, &graph.steps[at]);
        graph_free(&graph);
    }
    f_names_free(&names);
    return *shown->run;
}
/* The file that an agent's step declares as its result, from the graph's row
 * "profile_args STEP - - FILE"; "-" when it names none. */
static void result_find(struct shown *shown) {
    char path[F_PATH], *text = f_path(path, sizeof(path), shown->run, "graph.tsv") ? NULL : f_read(path, F_LIMIT), *rest = NULL;
    for (char *line = text ? strtok_r(text, "\n", &rest) : NULL; line; line = strtok_r(NULL, "\n", &rest)) {
        const char *field[5]; size_t count = 0;
        for (char *at = line; count < 5; count++) { field[count] = at; at += strcspn(at, "\t"); if (*at) *at++ = '\0'; }
        if (!strcmp(field[0], "profile_args") && !strcmp(field[1], shown->step) && f_copy(shown->result, sizeof(shown->result), field[4])) *shown->result = '\0';
    }
    free(text);
}

/* --- what it left --- */

static size_t results_in(const struct shown *shown, const char *kind) {
    char directory[F_PATH], path[F_PATH]; struct f_names names = {0}; size_t count = 0;
    if (!f_path(directory, sizeof(directory), shown->attempt, kind) && f_names_load(&names, directory, ""))
        for (size_t i = 0; i < names.count && count < 3; i++) {
            if (!f_record_file(directory, names.names[i]) || (strcmp(shown->result, "-") && strcmp(shown->result, names.names[i])) || f_path(path, sizeof(path), directory, names.names[i])) continue;
            printf("Result (%s):\n", names.names[i]);
            print_end(path, 1024, 12); count++;
        }
    f_names_free(&names);
    return count;
}
/* What was sealed; what was not only when nothing was. */
static void results(const struct shown *shown) { if (!results_in(shown, "artifacts")) (void)results_in(shown, "outputs"); }

/* The exec run of the attempt: its output names it, and before there is any it
 * is the newest of the head that began with the step. */
static bool exec_find(const struct shown *shown, const char *execs, const char *head, char directory[F_PATH]) {
    char id[64], found[F_PATH] = ""; struct f_names names = {0}; int64_t newest = -1;
    if (attempt_exec(shown->attempt, id)) return !f_format(directory, F_PATH, "%s/%s/%s", execs, id, head) && f_record_directory(directory, ".");
    if (f_names_load(&names, execs, "run_")) for (size_t i = 0; i < names.count; i++) {
        int64_t started;
        if (f_format(found, sizeof(found), "%s/%s/%s", execs, names.names[i], head) || !f_record_file(found, "started-at")) continue;
        started = f_record_number(found, "started-at");
        if (started >= shown->started && started > newest && !f_copy(directory, F_PATH, found)) newest = started;
    }
    f_names_free(&names);
    return newest >= 0;
}
static void live_output(const struct shown *shown, const char *exec) {
    char path[F_PATH], *text = NULL; struct hydra_text lines = {0};
    puts("Live output (read-only; refreshes while the step runs):");
    if (!f_path(path, sizeof(path), exec, ".provider-stdout") && agent_stream_lines(shown->profile, path, 60, &lines)) text = hydra_text_take(&lines);
    if (text) print_clean(text, strlen(text)); else puts("The live output could not be read.");
    hydra_text_free(&lines); free(text);
}
static void agent_output(const struct shown *shown, const char *exec) {
    bool runs = !strcmp(shown->state, "running");
    if (runs && f_record_file(exec, ".provider-stdout")) live_output(shown, exec);
    else if (!f_record_file(exec, "agent.json")) puts("Waiting for the agent to start.");
    else if (runs) puts("The agent has started; its output appears here as it arrives.");
    else {
        printf("The step finished (%s). Provider output is kept only while the step runs\nunless retention was requested; its receipt and declared result remain.\n", *shown->state ? shown->state : "unknown");
        results(shown);
    }
}
static void command_output(const struct shown *shown, const char *exec) {
    static const char *const streams[] = {"stdout", "stderr"}; char path[F_PATH]; bool any = false, runs = !strcmp(shown->state, "running");
    for (size_t i = 0; i < 2; i++) {
        FILE *file = f_path(path, sizeof(path), exec, streams[i]) ? NULL : fopen(path, "r"); bool empty = !file || getc(file) == EOF;
        if (file) (void)fclose(file);
        if (empty) continue;
        printf("Command %s (last lines):\n", streams[i]); print_end(path, 3072, 30); any = true;
    }
    if (!any) puts(runs ? "The command is running; its output appears here as it arrives." : "The command printed no output.");
    if (!runs) results(shown);
}
static void title(const struct shown *shown) {
    struct hydra_text title = {0}; char *line;
    hydra_text_format(&title, "Step %s (%s%s%s) %s, attempt %lld, run %s\n", shown->step, shown->kind, shown->agent ? ", " : "", shown->agent ? shown->profile : "", *shown->state ? shown->state : "unknown", shown->attempts, strrchr(shown->run, '/') + 1);
    if ((line = hydra_text_take(&title))) print_clean(line, strlen(line));
    free(line);
}
static void body(const struct shown *shown, const char *execs, const char *branch) {
    char exec[F_PATH]; struct f_head head;
    if (f_head_of_branch(branch, &head) && exec_find(shown, execs, head.id, exec)) {
        if (shown->agent) agent_output(shown, exec); else command_output(shown, exec);
    } else if (!strcmp(shown->state, "running")) puts("Waiting for the step to start its command.");
    else { puts("No command output is recorded for this step."); results(shown); }
}
int output_print(const char *branch) {
    char project[F_PATH], id[64], runs[F_PATH], execs[F_PATH]; struct shown shown;
    if (!f_project_directory(project, id)) { puts("Hydra project identity is unavailable."); return 0; }
    if (f_path(runs, sizeof(runs), project, "workflows/runs") || f_path(execs, sizeof(execs), project, "exec")) return 1;
    if (!step_find(&shown, runs, branch)) { printf("No workflow step has run on %s yet.\n", branch); return 0; }
    if (shown.agent) result_find(&shown);
    title(&shown); body(&shown, execs, branch);
    return 0;
}
