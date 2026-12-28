#include "fleet/waiting/waiting.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool request_directory(const struct instance *instance, const char *since, const char *key, char out[F_PATH]) {
    const char *last = strrchr(key, '/');
    if (!strcmp(key, "turn")) return !f_format(out, F_PATH, "%s/requests/turn", instance->directory);
    return !f_format(out, F_PATH, "%s/requests/%s-%s", instance->directory, since, last ? last + 1 : key);
}
static bool keep(const char *directory, const char *name, const char *text) {
    char path[F_PATH];
    return !f_path(path, sizeof(path), directory, name) && !f_write(path, text, strlen(text), true);
}
static void drop(const char *directory) { if (f_remove_tree(directory)) fprintf(stderr, "Warning: %s could not be removed\n", directory); }

void request_turn(const struct instance *instance, const struct call *call) {
    char directory[F_PATH];
    if (!request_directory(instance, "", "turn", directory)) return;
    if (f_present(directory) == F_FOUND) drop(directory);
    if (f_mkdirs(directory) || !keep(directory, "text", call->text)) fputs("Warning: what the agent said was not kept\n", stderr);
}
bool request_offer(const char *directory, const struct call *call) {
    char parent[F_PATH];
    if (call->big || !strcmp(call->mode, "dontAsk") || f_copy(parent, sizeof(parent), directory)) return false;
    *strrchr(parent, '/') = '\0';
    if (f_mkdirs(parent) || mkdir(directory, 0700)) return false;
    if (keep(directory, "text", call->text) && keep(directory, "input", call->input) && (!*call->questions || keep(directory, "questions", call->questions)) &&
        f_record_put_number(directory, "listener", (int64_t)getpid())) return true;
    drop(directory);
    return false;
}

/* --- the hook's side --- */

/* The hook's own shell stands between the agent and this process. */
static bool agent_pid(char pid[32]) {
    char parent[32], *argv[] = {(char *)"ps", (char *)"-o", (char *)"ppid=", (char *)"-p", parent, NULL}, *line, *digits; bool known;
    if (f_format(parent, sizeof(parent), "%ld", (long)getppid())) return false;
    line = f_answer_line(argv); digits = line ? line + strspn(line, " ") : NULL;
    if (digits) digits[strcspn(digits, " ")] = '\0';
    known = digits && *digits && !f_copy(pid, 32, digits);
    free(line);
    return known || !f_copy(pid, 32, parent);
}
/* The rename tells the reply that Claude Code has the answer, not before. */
static bool pass_on(const char *directory) {
    char answer[F_PATH], taken[F_PATH], passed[F_PATH], *text;
    if (f_path(answer, sizeof(answer), directory, "answer") || f_format(taken, sizeof(taken), "%s.taken", directory) || f_format(passed, sizeof(passed), "%s.passed", directory)) return false;
    if (rename(answer, taken)) return false;
    text = f_read(taken, F_LIMIT);
    if (text && fputs(text, stdout) >= 0 && !fflush(stdout) && rename(taken, passed)) fputs("Warning: the answer is not confirmed\n", stderr);
    free(text);
    return true;
}
void request_await(const struct instance *instance, const char *directory, const char *since, const char *key) {
    char agent[32]; bool answered = false;
    if (agent_pid(agent)) while (!f_stopped) {
        if ((answered = pass_on(directory))) break;
        if (!instance_current(instance) || f_process_ended(agent) || !record_open(instance, since, key)) break;
        f_pause(200);
    }
    drop(directory);
    /* An answered request waits no longer, although its tool may still run. */
    if (answered) record_drop(instance, since, key);
}

/* --- the side of hydra reply --- */

static bool beside(const char *directory, const char *end, char out[F_PATH]) { return !f_format(out, F_PATH, "%s.%s", directory, end); }
static bool there(const char *path) { return f_present(path) == F_FOUND; }
static enum handed put(const struct instance *instance, const char *directory, const char *since, const char *key, const char *decision, const char *answer, const char *taken) {
    struct hydra_text text = {0}; char *whole; enum handed result = HANDED_UNWRITTEN;
    if (!record_open(instance, since, key)) return HANDED_ENDED;
    if (there(answer) || there(taken)) return HANDED_TWICE;
    hydra_text_format(&text, "{\"hookSpecificOutput\":{\"hookEventName\":\"PermissionRequest\",\"decision\":%s}}\n", decision);
    whole = hydra_text_take(&text);
    if (whole && there(directory) && !f_write(answer, whole, strlen(whole), true)) result = HANDED;
    free(whole);
    return result;
}
/* Taking it back and the hook's taking it are both a rename: one wins. */
static bool withdraw(const char *directory, const char *answer) {
    char back[F_PATH];
    if (!beside(directory, "withdrawn", back) || rename(answer, back)) return false;
    (void)unlink(back);
    return true;
}
enum handed request_hand_over(const struct instance *instance, const char *directory, const char *since, const char *key, const char *decision) {
    char answer[F_PATH], taken[F_PATH], passed[F_PATH]; enum handed result;
    if (f_path(answer, sizeof(answer), directory, "answer") || !beside(directory, "taken", taken) || !beside(directory, "passed", passed)) return HANDED_UNWRITTEN;
    if (!instance_lock(instance, "answer an agent")) return HANDED_BUSY;
    result = put(instance, directory, since, key, decision, answer, taken);
    instance_unlock(instance);
    if (result != HANDED) return result;
    for (int i = 0; i < 100 && !there(passed) && (there(answer) || there(taken)); i++) f_pause(50);
    if (withdraw(directory, answer)) return HANDED_LEFT;
    if (!unlink(passed)) return HANDED;
    return unlink(taken) ? HANDED_LATE : HANDED_UNCONFIRMED;
}
