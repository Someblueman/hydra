#define _XOPEN_SOURCE 700
#include "fleet/head/spawn.h"
#include "fleet/state/records.h"
#include "fleet/state/trust.h"
#include "fleet/support/files.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define CONFIG_LIMIT (1024U * 1024U)

/* --- lists --- */

void words_add(struct words *words, const char *word, size_t length) {
    char **grown = words->failed ? NULL : realloc(words->at, (words->count + 1) * sizeof(*grown)), *copy;
    if (!grown) { words->failed = true; return; }
    words->at = grown;
    if (!(copy = malloc(length + 1))) { words->failed = true; return; }
    memcpy(copy, word, length); copy[length] = '\0';
    words->at[words->count++] = copy;
}
void words_free(struct words *words) {
    for (size_t i = 0; i < words->count; i++) free(words->at[i]);
    free(words->at);
    *words = (struct words){0};
}
static bool is_set(const char *name) { const char *value = getenv(name); return value && *value; }

/* --- where they are --- */

static bool directory_at(struct settings *found, const char *const roots[3], size_t at) {
    const char *root = roots[at];
    if (at == 2) { found->root = ""; return !f_copy(found->path, sizeof(found->path), f_home); }
    found->root = root;
    return root && *root && !f_path(found->path, sizeof(found->path), root, ".hydra");
}
bool settings_directory(struct settings *found, const char *tree, const char *repository) {
    const char *const roots[3] = {tree, repository, ""};
    for (size_t at = 0; at < 3; at++) if (directory_at(found, roots, at) && f_record_directory(found->path, ".")) return true;
    return false;
}
bool settings_config(struct settings *found, const char *tree, const char *repository) {
    static const char *const names[] = {"config.yml", "config.yaml"}; const char *const roots[3] = {tree, repository, ""}; char directory[F_PATH];
    for (size_t at = 0; at < 6; at++) {
        if (!directory_at(found, roots, at / 2) || !f_record_file(found->path, names[at % 2])) continue;
        return !f_copy(directory, sizeof(directory), found->path) && !f_path(found->path, sizeof(found->path), directory, names[at % 2]);
    }
    return false;
}
bool settings_trusted(const struct settings *found) { return !*found->root || f_settings_trusted(found->root); }

/* --- lines --- */

static const char *trimmed(const char *line, size_t *length) {
    while (*length && isspace((unsigned char)*line)) { line++; (*length)--; }
    while (*length && isspace((unsigned char)line[*length - 1])) (*length)--;
    return line;
}
/* "word:" at the start of a line. */
static bool key_line(const char *line) {
    size_t length = strspn(line, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_");
    return length && line[length] == ':';
}
static void add_setup(struct words *commands, const char *line, size_t length) {
    line = trimmed(line, &length);
    if (length < 2 || line[0] != '-' || !isspace((unsigned char)line[1])) return;
    line++; length--;
    line = trimmed(line, &length);
    if (length) words_add(commands, line, length);
}
void setup_commands(struct words *commands, const char *config) {
    char *text = f_read(config, CONFIG_LIMIT); bool inside = false;
    for (const char *line = text; line && *line; line += strcspn(line, "\n"), line += *line == '\n') {
        if (key_line(line)) inside = !strncmp(line, "setup:", 6);
        else if (inside) add_setup(commands, line, strcspn(line, "\n"));
    }
    if (!text) commands->failed = true;
    free(text);
}
void startup_commands(struct words *commands, const char *tree, const char *repository, bool quiet) {
    struct settings found; char path[F_PATH], *text;
    if (!settings_directory(&found, tree, repository) || !f_record_file(found.path, "startup")) return;
    if (!settings_trusted(&found)) { if (!quiet) fputs("Warning: skipped untrusted repository startup commands\n", stderr); return; }
    text = f_path(path, sizeof(path), found.path, "startup") ? NULL : f_read(path, CONFIG_LIMIT);
    for (const char *line = text; line && *line; line += strcspn(line, "\n"), line += *line == '\n') {
        size_t length = strcspn(line, "\n"); const char *word = trimmed(line, &length);
        if (length && *word != '#') words_add(commands, word, length);
    }
    free(text);
}

/* --- setup --- */

static void become_command(const char *tree, const char *command, const int ends[2]) {
    int null = open("/dev/null", O_RDONLY);
    if (null < 0 || dup2(null, STDIN_FILENO) < 0 || dup2(ends[1], STDOUT_FILENO) < 0 || dup2(ends[1], STDERR_FILENO) < 0 || chdir(tree)) _exit(1);
    (void)close(null); (void)close(ends[0]); (void)close(ends[1]);
    execlp("sh", "sh", "-c", command, (char *)NULL);
    _exit(127);
}
static void show(FILE *output) {
    char *line = NULL; size_t size = 0; ssize_t length;
    while ((length = getline(&line, &size, output)) > 0) fprintf(stderr, "[setup]   %s%s", line, line[length - 1] == '\n' ? "" : "\n");
    free(line);
}
/* Its exit status, with 128 and the signal that ended it. */
static int run_one(const char *tree, const char *command) {
    int ends[2], status = 0; pid_t pid; FILE *output;
    if (pipe(ends)) return 1;
    (void)fflush(NULL);
    if (!(pid = fork())) become_command(tree, command, ends);
    (void)close(ends[1]);
    if ((output = fdopen(ends[0], "r"))) { show(output); (void)fclose(output); } else (void)close(ends[0]);
    if (pid < 0) return 1;
    while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) return 1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
static bool run_all(const struct words *commands, const char *tree) {
    fprintf(stderr, "[setup] Running %zu setup command(s)...\n", commands->count);
    for (size_t i = 0; i < commands->count; i++) {
        const char *command = commands->at[i]; int status;
        fprintf(stderr, "[setup] (%zu/%zu) %s\n", i + 1, commands->count, command);
        if (!(status = run_one(tree, command))) continue;
        fprintf(stderr, "[setup] Command failed (exit code %d): %s\n", status, command);
        if (!is_set("HYDRA_SETUP_CONTINUE")) { fputs("[setup] Aborting (set HYDRA_SETUP_CONTINUE=1 to continue on failure)\n", stderr); return false; }
        fputs("[setup] Continuing despite failure (HYDRA_SETUP_CONTINUE set)\n", stderr);
    }
    fprintf(stderr, "[setup] Complete (%zu command(s) executed)\n", commands->count);
    return true;
}
static bool run_setup(const char *tree, const char *repository) {
    struct settings found; struct words commands = {0}; bool done;
    if (!settings_config(&found, tree, repository)) return true;
    if (!settings_trusted(&found)) {
        fputs("Error: repository setup config is not trusted or changed\nNext: review .hydra/config.yml and run 'hydra init --trust'\n", stderr);
        return false;
    }
    /* Skipping the commands does not skip the question of trust. */
    if (is_set("HYDRA_SKIP_SETUP")) return true;
    setup_commands(&commands, found.path);
    done = !commands.failed && (!commands.count || run_all(&commands, tree));
    words_free(&commands);
    return done;
}
bool setup_run(const char *tree, const char *repository) {
    if (run_setup(tree, repository)) return true;
    fputs("Error: Environment setup failed\n", stderr);
    if (!is_set("HYDRA_SETUP_CONTINUE")) return false;
    fputs("Warning: Continuing despite setup failure (HYDRA_SETUP_CONTINUE set)\n", stderr);
    return true;
}
