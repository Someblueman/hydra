#define _XOPEN_SOURCE 700
#include "fleet/waiting/waiting.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "hydra_usage.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* --- the session files --- */

struct files { char **paths; int count; bool failed; };
static void add_file(struct files *files, const char *path) {
    char **grown = realloc(files->paths, ((size_t)files->count + 1) * sizeof(*grown));
    if (grown) files->paths = grown;
    if (!grown || !(files->paths[files->count] = strdup(path))) { files->failed = true; return; }
    files->count++;
}
static void files_free(struct files *files) {
    for (int i = 0; i < files->count; i++) free(files->paths[i]);
    free(files->paths);
}
static bool named(const char *name, const char *start) {
    size_t length = strlen(name);
    return !strncmp(name, start, strlen(start)) && length > 6 && !strcmp(name + length - 6, ".jsonl");
}
/* The *.jsonl files below a directory whose names begin with start and that
 * changed after since. Links are not followed. */
static void find_files(struct files *files, const char *directory, const char *start, time_t since, int depth) {
    struct f_names names; char path[F_PATH]; struct stat info;
    if (!depth) return;
    if (!f_names_load(&names, directory, "")) { files->failed = true; return; }
    for (size_t i = 0; i < names.count; i++) {
        if (f_path(path, sizeof(path), directory, names.names[i]) || lstat(path, &info)) continue;
        if (S_ISDIR(info.st_mode)) find_files(files, path, start, since, depth - 1);
        else if (S_ISREG(info.st_mode) && named(names.names[i], start) && info.st_mtime >= since) add_file(files, path);
    }
    f_names_free(&names);
}
static void codex_files(struct files *files, time_t since) {
    const char *own = getenv("CODEX_HOME"), *home = getenv("HOME"); char path[F_PATH]; bool set = own && *own;
    if (!f_format(path, sizeof(path), "%s%s/sessions", set ? own : home ? home : "", set ? "" : "/.codex")) find_files(files, path, "rollout-", since, 8);
}
/* Its transcript, and the files that subagents write of their own. */
static void claude_files(struct files *files, const char *transcript) {
    char path[F_PATH]; struct stat info;
    if (stat(transcript, &info) || !S_ISREG(info.st_mode)) return;
    add_file(files, transcript);
    if (!f_format(path, sizeof(path), "%.*s/subagents", (int)(strlen(transcript) - 6), transcript)) find_files(files, path, "", 0, 8);
}
/* What names the sums beside the instance: Claude Code's session. */
static bool session_name(char out[128], const char *profile, const char *transcript) {
    const char *last = transcript ? strrchr(transcript, '/') : NULL;
    if (!strcmp(profile, "codex")) return !f_copy(out, 128, "codex");
    if (!last || *transcript != '/' || !named(last + 1, "") || f_copy(out, 128, last + 1)) return false;
    out[strlen(out) - 6] = '\0';
    return !out[strspn(out, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")];
}

/* --- the sums --- */

/* The rows of text that begin with kind, to free. */
static char *rows_of(const char *text, char kind) {
    struct hydra_text rows = {0};
    for (size_t length; *text; text += length + (text[length] == '\n')) {
        length = strcspn(text, "\n");
        if (*text == kind) hydra_text_format(&rows, "%.*s\n", (int)length, text);
    }
    return hydra_text_take(&rows);
}
/* The directory is private, and nothing is written through a link. */
static bool keep(const char *directory, const char *name, const char *rows) {
    char path[F_PATH]; struct stat info;
    if (!*rows) return true;
    if ((!lstat(directory, &info) && S_ISLNK(info.st_mode)) || f_path(path, sizeof(path), directory, name) || (!lstat(path, &info) && S_ISLNK(info.st_mode))) return false;
    return !f_mkdirs(directory) && !f_write(path, rows, strlen(rows), true);
}
static char *add_up(const struct instance *instance, const char *profile, const struct files *files) {
    char *tree = f_head_field(&instance->head, "worktree"), *real = tree ? realpath(tree, NULL) : NULL, *rows = NULL, *nothing = NULL; size_t size, unused; bool done;
    FILE *out = open_memstream(&rows, &size), *err = open_memstream(&nothing, &unused);
    /* The agents write down the physical path. */
    done = out && err && tree && !hydra_usage_agent(profile, (unsigned long long)f_record_number(instance->directory, "started-at"), real ? real : tree, files->paths, files->count, out, err);
    if (out && fclose(out)) done = false;
    if (err) (void)fclose(err);
    free(nothing); free(tree); free(real);
    if (!done) { free(rows); return NULL; }
    return rows;
}
/* Not over newer limits: this agent may not have been the last to answer. */
static bool keep_limits(const char *profile, const char *rows) {
    char directory[F_PATH], path[F_PATH], *known, *fresh = rows_of(rows, 'L'), *merged = NULL; struct hydra_text all = {0}; size_t size; FILE *in, *out; bool done = false;
    if (!fresh || !*fresh || f_path(directory, sizeof(directory), f_home, "limits") || f_path(path, sizeof(path), directory, profile)) { free(fresh); return fresh != NULL; }
    known = f_read(path, F_LIMIT);
    hydra_text_add(&all, fresh);
    if (known) hydra_text_add(&all, known);
    free(fresh); free(known);
    if (!(fresh = hydra_text_take(&all))) return false;
    in = fmemopen(fresh, strlen(fresh), "r"); out = open_memstream(&merged, &size);
    if (in && out) done = !hydra_usage_merge(in, out);
    if (in) (void)fclose(in);
    if (out && fclose(out)) done = false;
    done = done && keep(directory, profile, merged);
    free(fresh); free(merged);
    return done;
}
static bool keep_sums(const struct instance *instance, const char *session, const char *rows) {
    char directory[F_PATH], name[256], *sums = rows_of(rows, 'D'); bool done;
    done = sums && !f_format(directory, sizeof(directory), "%s/projects/%s/usage", f_state_root(), instance->head.project) && !f_format(name, sizeof(name), "%s.%s", instance->id, session) && keep(directory, name, sums);
    free(sums);
    return done;
}
void usage_record(const struct instance *instance, const char *profile, const char *transcript) {
    struct files files = {0}; char session[128], *rows; time_t since = (time_t)f_record_number(instance->directory, "started-at"); bool codex = !strcmp(profile, "codex");
    if (!since || (!codex && strcmp(profile, "claude")) || !session_name(session, profile, transcript)) return;
    if (codex) codex_files(&files, since); else claude_files(&files, transcript);
    if (files.count && !files.failed) {
        rows = add_up(instance, profile, &files);
        if (!rows || !keep_sums(instance, session, rows) || !keep_limits(profile, rows)) fputs("Warning: what the agent used was not added up\n", stderr);
        free(rows);
    }
    files_free(&files);
}
