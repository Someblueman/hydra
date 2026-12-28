#define _XOPEN_SOURCE 700
#include "fleet/land/land.h"
#include "fleet/state/locks.h"
#include "fleet/state/project.h"
#include "fleet/state/stage.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include <ctype.h>
#include <fnmatch.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#define MOST_HISTORY 100
struct pack { struct subject subject; bool diff; struct f_names files, artifacts; const char *note; int64_t history; struct f_stage stage; struct hydra_text manifest; char id[64], path[F_PATH]; };

/* --- what is not packed --- */

/* Broader than what Hydra leaves out of its own commits (secret in
 * src/fleet/steps/commit.c), which it includes: a refused file can be renamed,
 * but a leaked one cannot be taken back. */
static bool matches(const char *text, const char *const patterns[]) {
    for (; *patterns; patterns++) if (!fnmatch(*patterns, text, 0)) return true;
    return false;
}
static bool sensitive(const char *path) {
    static const char *const examples[] = {"*.example", "*.sample", "*.template", "*.dist", NULL}, *const names[] = {"*.jks", "*.keystore", "id_dsa*", "id_ecdsa*", "id_ed25519*", ".netrc", ".npmrc", ".pypirc", NULL},
        *const paths[] = {".env", "*/.env", ".env.*", "*/.env.*", "*.pem", "*.key", "*credentials*", "*secret*", "*token*", "*id_rsa*", "*.p12", "*.pfx", NULL};
    char lower[F_PATH]; const char *name;
    if (f_copy(lower, sizeof(lower), path)) return true;
    for (char *at = lower; *at; at++) *at = (char)tolower((unsigned char)*at);
    name = strrchr(lower, '/'); name = name ? name + 1 : lower;
    return (!matches(name, examples) && matches(name, names)) || matches(lower, paths);
}

/* --- its parts --- */

static bool add_row(struct pack *pack, const char *kind, const char *name, const char *directory, const char *file) {
    char path[F_PATH], digest[72]; struct stat info;
    if (f_path(path, sizeof(path), directory, file) || stat(path, &info) || !S_ISREG(info.st_mode) || !f_record_digest(directory, file, digest)) return false;
    hydra_text_format(&pack->manifest, "%s\t%s\t%lld\t%s\n", kind, name, (long long)info.st_size, digest);
    return true;
}
static bool put_files(struct pack *pack) {
    const struct f_caller *by = &pack->subject.by;
    for (size_t i = 0; i < pack->files.count; i++) {
        const char *name = pack->files.names[i];
        if (!path_pattern(name)) return f_say_no(by, "invalid_input", "use a path inside the worktree", "'%s' is not a relative path", name);
        if (sensitive(name)) return f_say_no(by, "sensitive_path", "rename the file if it holds no secret", "refusing sensitive manifest path '%s'", name);
        if (!add_row(pack, "file", name, pack->subject.worktree, name)) return f_say_no(by, "file_not_found", "name a file of the head's worktree", "'%s' cannot be read in %s", name, pack->subject.worktree);
    }
    return true;
}
static bool put_git(struct pack *pack, const char *kind, const char *name, const char *const args[]) {
    char path[F_PATH];
    return !f_path(path, sizeof(path), pack->stage.path, name) && !git_save(pack->subject.worktree, path, 2, args) && add_row(pack, kind, name, pack->stage.path, name);
}
static bool put_diff(struct pack *pack) {
    struct f_names changed; const char *refused = NULL; bool good;
    if (!pack->diff) return true;
    good = changed_files(&changed, &pack->subject);
    for (size_t i = 0; good && !refused && i < changed.count; i++) if (sensitive(changed.names[i])) refused = changed.names[i];
    if (refused) good = f_say_no(&pack->subject.by, "sensitive_path", "commit or remove it, or pack single files with --file", "refusing diff containing sensitive path '%s'", refused);
    else if (!good || !put_git(pack, "diff", "diff.patch", (const char *const[]){"diff", "--binary", pack->subject.base, "--", NULL})) good = f_say_no(&pack->subject.by, "git_failed", "run git status in its worktree", "the changes of '%s' cannot be read", pack->subject.branch);
    f_names_free(&changed);
    return good;
}
static bool put_note(struct pack *pack) {
    if (!pack->note || !*pack->note) return true;
    f_stage_put_text(&pack->stage, "notes.txt", pack->note, "\n");
    return (!pack->stage.failed && add_row(pack, "notes", "notes.txt", pack->stage.path, "notes.txt")) || f_say_failed(&pack->subject.by);
}
static bool put_history(struct pack *pack) {
    char count[32];
    if (!pack->history) return true;
    return (!f_format(count, sizeof(count), "%lld", (long long)pack->history) && put_git(pack, "history", "history.tsv", (const char *const[]){"log", "-n", count, "--format=%H%x09%aI%x09%s", NULL})) ||
        f_say_no(&pack->subject.by, "git_failed", "run git log in its worktree", "the history of '%s' cannot be read", pack->subject.branch);
}
static bool digest_of(const char *file, char digest[72]) {
    const char *slash = strrchr(file, '/'); char directory[F_PATH];
    if (!slash) return f_record_digest(".", file, digest);
    return !f_format(directory, sizeof(directory), "%.*s", (int)(slash - file) + 1, file) && f_record_digest(directory, slash + 1, digest);
}
/* A file by its size and digest; anything else, such as a folder, by its name. */
static void artifact_row(struct hydra_text *rows, const char *name) {
    struct stat info; char digest[72];
    if (stat(name, &info) || !S_ISREG(info.st_mode)) hydra_text_format(rows, "%s\t-\t-\n", name);
    else if (digest_of(name, digest)) hydra_text_format(rows, "%s\t%lld\t%s\n", name, (long long)info.st_size, digest);
    else rows->failed = true;
}
static bool put_artifacts(struct pack *pack) {
    struct hydra_text rows = {0}; char *text;
    if (!pack->artifacts.count) return true;
    for (size_t i = 0; i < pack->artifacts.count; i++) artifact_row(&rows, pack->artifacts.names[i]);
    if ((text = hydra_text_take(&rows))) f_stage_put_text(&pack->stage, "artifacts.tsv", text, ""); else pack->stage.failed = true;
    free(text);
    return (!pack->stage.failed && add_row(pack, "artifact-references", "artifacts.tsv", pack->stage.path, "artifacts.tsv")) || f_say_failed(&pack->subject.by);
}

/* --- all of it --- */

static bool put_parts(struct pack *pack) { return put_files(pack) && put_diff(pack) && put_note(pack) && put_history(pack) && put_artifacts(pack); }
static bool make(struct pack *pack) {
    char packs[F_PATH]; char *manifest; bool good;
    if (f_path(packs, sizeof(packs), pack->subject.head.directory, "context-packs") || f_mkdirs(packs) || !f_id_new("pack_", pack->subject.head.id, pack->id) || f_path(pack->path, F_PATH, packs, pack->id)) return f_say_failed(&pack->subject.by);
    pack->stage = f_stage_open(packs, "pack");
    f_stage_put(&pack->stage, "pack-id", pack->id); f_stage_put(&pack->stage, "schema-version", "1"); f_stage_put(&pack->stage, "head-id", pack->subject.head.id); f_stage_put_time(&pack->stage, "created-at", time(NULL));
    good = !pack->stage.failed ? put_parts(pack) : f_say_failed(&pack->subject.by);
    if ((manifest = hydra_text_take(&pack->manifest)) && good) f_stage_put_text(&pack->stage, "manifest.tsv", manifest, ""); else pack->stage.failed = true;
    free(manifest);
    return f_stage_publish(&pack->stage, pack->path) || (good && f_say_failed(&pack->subject.by));
}
/* Takes the options that can be given more than once out of the words. */
static bool take_many(struct pack *pack, int *argc, char **argv) {
    int kept = 0;
    for (int i = 0; i < *argc; i++) {
        struct f_names *names = !strcmp(argv[i], "--file") ? &pack->files : !strcmp(argv[i], "--artifact") ? &pack->artifacts : NULL;
        if (!names) { argv[kept++] = argv[i]; continue; }
        if (++i == *argc || !*argv[i] || strpbrk(argv[i], "\t\n")) return f_say_no(&pack->subject.by, "invalid_input", "run hydra context --help", "%s needs a path without tabs and line breaks", argv[i - 1]);
        if (!names_add(names, argv[i])) return f_say_failed(&pack->subject.by);
    }
    *argc = kept;
    return true;
}
static bool create(struct pack *pack, int argc, char **argv) {
    const struct f_option options[] = {{.name = "--diff", .flag = &pack->diff}, {.name = "--note", .text = &pack->note}, {.name = "--history", .number = &pack->history, .least = 0, .most = MOST_HISTORY}, {.name = NULL}};
    const struct f_caller *by = &pack->subject.by; char lock[160]; bool made;
    argc -= 2; argv += 2;
    if (!take_many(pack, &argc, argv) || !f_options(by, options, argc, argv)) return false;
    if (!pack->diff && !pack->files.count && !pack->artifacts.count && !pack->history && (!pack->note || !*pack->note)) return f_say_no(by, "invalid_input", "select at least one typed input", "context pack is empty");
    if (!subject_load(&pack->subject, argv[-1])) return false;
    if (f_format(lock, sizeof(lock), "context_%s", pack->subject.head.id)) return f_say_failed(by);
    if (!f_lock(lock, "typed context pack")) return f_say_no(by, "busy", "try again in a moment", "another context pack of '%s' is being made", pack->subject.branch);
    made = make(pack);
    f_unlock(lock);
    return made;
}
int context_command(int argc, char **argv) {
    struct pack pack = {.subject = {.by = {.command = "context"}}}; bool made;
    f_caller_json(&pack.subject.by, &argc, argv);
    if (!argc || strcmp(argv[0], "create")) return f_say_no(&pack.subject.by, "invalid_input", "run hydra context create <head> [options]", "action must be create") ? 0 : 1;
    if (!subject_words(&pack.subject, argc, argv, "run hydra context create <head> [options]")) return 1;
    made = create(&pack, argc, argv);
    if (made && pack.subject.by.json) {
        fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"context\",\"data\":{\"branch\":", stdout); f_print_json(pack.subject.branch);
        printf(",\"pack_id\":\"%s\",\"path\":", pack.id); f_print_json(pack.path); puts("}}");
    } else if (made) printf("Context pack %s\n  path: %s\n", pack.id, pack.path);
    f_names_free(&pack.files); f_names_free(&pack.artifacts);
    return made ? 0 : 1;
}
