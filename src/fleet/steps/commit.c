#define _XOPEN_SOURCE 700
#include "fleet/state/records.h"
#include "fleet/steps/steps.h"
#include <ctype.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* --- names --- */

struct names { char **items; size_t count, room; };
static void names_free(struct names *names) {
    for (size_t i = 0; i < names->count; i++) free(names->items[i]);
    free(names->items);
    *names = (struct names){0};
}
static bool names_add(struct names *names, const char *name) {
    if (wdr_grow((void **)&names->items, &names->room, names->count, sizeof(*names->items)) || !(names->items[names->count] = strdup(name))) return false;
    names->count++;
    return true;
}
static void names_sort(struct names *names) { if (names->count) qsort(names->items, names->count, sizeof(*names->items), f_string_order); }
/* Where a sorted list has the name; its count when it has not. */
static size_t names_at(const struct names *names, const char *name) {
    char **found = names->count ? bsearch(&name, names->items, names->count, sizeof(*names->items), f_string_order) : NULL;
    return found ? (size_t)(found - names->items) : names->count;
}
static bool names_has(const struct names *names, const char *name) { return names_at(names, name) < names->count; }
static bool names_save(const struct names *names, const char *directory, const char *file) {
    struct hydra_text text = {0}; char path[F_PATH], *whole; bool saved;
    hydra_text_add(&text, "");
    for (size_t i = 0; i < names->count; i++) hydra_text_format(&text, "%s\n", names->items[i]);
    whole = hydra_text_take(&text);
    saved = whole && !f_path(path, sizeof(path), directory, file) && !f_write(path, whole, strlen(whole), true);
    free(whole);
    return saved;
}
/* Every name from a stream, separated by end. */
static bool names_read(struct names *names, FILE *in, int end, bool (*wanted)(const char *name)) {
    char *line = NULL; size_t size = 0; ssize_t length; bool good = true;
    while (good && (length = getdelim(&line, &size, end, in)) > 0) {
        if (line[length - 1] == (char)end) line[length - 1] = '\0';
        if (*line && (!wanted || wanted(line))) good = names_add(names, line);
    }
    free(line);
    return good && !ferror(in);
}
static bool names_load(struct names *names, const char *directory, const char *file) {
    char path[F_PATH]; FILE *in = f_path(path, sizeof(path), directory, file) ? NULL : fopen(path, "r"); bool good = in && names_read(names, in, '\n', NULL);
    if (in) (void)fclose(in);
    return good;
}
static bool names_of_git(struct names *names, const char *tree, int errors, int end, bool (*wanted)(const char *name), const char *const args[]) {
    struct git git; bool good;
    if (!git_open(&git, tree, errors, args)) return false;
    good = names_read(names, git.out, end, wanted);
    return !git_close(&git) && good;
}

/* --- what git ignores --- */

static bool ends_with(const char *text, const char *end) {
    size_t length = strlen(text), tail = strlen(end);
    return length >= tail && !strcmp(text + length - tail, end);
}
static bool cache_directory(const char *part, size_t length) {
    static const char *const caches[] = {"node_modules", "__pycache__", ".pytest_cache", ".mypy_cache", ".ruff_cache", ".tox", ".venv", ".gradle", ".cache"};
    for (size_t i = 0; i < sizeof(caches) / sizeof(*caches); i++) if (strlen(caches[i]) == length && !strncmp(part, caches[i], length)) return true;
    return false;
}
/* Whether it is not of a cache that tools make again. */
static bool worth_naming(const char *name) {
    const char *part = name;
    for (size_t length; part[length = strcspn(part, "/")]; part += length + 1) if (cache_directory(part, length)) return false;
    return strcmp(part, ".DS_Store") != 0 && !ends_with(name, ".pyc") && !ends_with(name, ".pyo") && !ends_with(name, ".o");
}
/* A name that git has to quote stays quoted. */
static bool ignored(struct names *names, const char *tree, bool directories) {
    const char *const args[] = {"-c", "core.quotePath=false", "ls-files", "--others", "--ignored", "--exclude-standard", directories ? "--directory" : NULL, NULL};
    return names_of_git(names, tree, -1, '\n', worth_naming, args);
}
bool step_note_ignored(const struct step *step) {
    struct names names = {0}; bool saved = ignored(&names, step->tree, false) && names_save(&names, step->record, "ignored-before");
    names_free(&names);
    return saved;
}
/* The outermost of the directories that holds the file, or their count. */
static size_t holder(const struct names *directories, const char *name) {
    size_t found = directories->count; char *part = strdup(name);
    for (char *slash = part ? strchr(part, '/') : NULL; slash && found == directories->count; slash = strchr(slash + 1, '/')) {
        char next = slash[1];
        slash[1] = '\0'; found = names_at(directories, part); slash[1] = next;
    }
    free(part);
    return found;
}
/* The files that are not in before; a directory that is all new as one. */
static bool add_new(const struct names *before, const struct names *now, const struct names *directories, struct names *made) {
    enum { UNSEEN, OLD, SHOWN }; char *seen = calloc(directories->count + 1, 1); bool good = seen != NULL;
    for (size_t i = 0; good && i < before->count; i++) seen[holder(directories, before->items[i])] = OLD;
    if (good) seen[directories->count] = OLD;
    for (size_t i = 0; good && i < now->count; i++) {
        size_t at;
        if (names_has(before, now->items[i])) continue;
        at = holder(directories, now->items[i]);
        if (seen[at] == OLD) good = names_add(made, now->items[i]);
        else if (seen[at] == UNSEEN) { seen[at] = SHOWN; good = names_add(made, directories->items[at]); }
    }
    free(seen);
    return good;
}
static bool is_directory(const char *name) { return ends_with(name, "/"); }
static void only_directories(struct names *names) {
    size_t kept = 0;
    for (size_t i = 0; i < names->count; i++) if (is_directory(names->items[i])) names->items[kept++] = names->items[i]; else free(names->items[i]);
    names->count = kept;
}
/* Lists the ignored files that were not there before the step in the attempt's
 * "ignored". They are in no commit, so the checks' evidence names them and
 * landing keeps the worktree that holds the only copy. */
static bool note_new_ignored(const struct step *step) {
    struct names before = {0}, now = {0}, directories = {0}, made = {0}; bool good;
    if (!f_record_file(step->record, "ignored-before")) return true;
    good = names_load(&before, step->record, "ignored-before") && ignored(&now, step->tree, false) && ignored(&directories, step->tree, true);
    only_directories(&directories);
    names_sort(&before); names_sort(&directories);
    good = good && add_new(&before, &now, &directories, &made) && (!made.count || names_save(&made, step->attempt, "ignored"));
    names_free(&before); names_free(&now); names_free(&directories); names_free(&made);
    return good;
}
static bool attempts_ignored(struct names *names, const char *run, const char *step) {
    char record[F_PATH], attempt[F_PATH]; struct f_names attempts; bool good = true;
    if (f_format(record, sizeof(record), "%s/steps/%s", run, step)) return false;
    if (!f_names_load(&attempts, record, "attempt-")) return false;
    for (size_t i = 0; good && i < attempts.count; i++)
        good = !f_path(attempt, sizeof(attempt), record, attempts.names[i]) && (!f_record_file(attempt, "ignored") || names_load(names, attempt, "ignored"));
    f_names_free(&attempts);
    return good;
}
/* A name that git quotes counts as still there. */
static bool still_there(const char *tree, const char *name) {
    char path[F_PATH]; struct stat entry;
    return *name == '"' || (!f_path(path, sizeof(path), tree, name) && !lstat(path, &entry));
}
static bool agents_ignored(struct names *names, const char *run, const char *head) {
    char path[F_PATH], *hooks = f_path(path, sizeof(path), run, "plan-hooks.tsv") ? NULL : f_read(path, F_LIMIT), *rest = NULL; bool good = true;
    for (char *line = hooks ? strtok_r(hooks, "\n", &rest) : NULL; line && good; line = strtok_r(NULL, "\n", &rest)) {
        char *more = NULL, *id = strtok_r(line, "\t", &more), *kind = strtok_r(NULL, "\t", &more), *on = strtok_r(NULL, "\t", &more);
        if (id && kind && on && !strcmp(kind, "agent") && !strcmp(on, head)) good = attempts_ignored(names, run, id);
    }
    free(hooks);
    names_sort(names);
    return good;
}
size_t step_ignored_left(const char *run, const char *head, const char *tree, struct hydra_text *text, size_t limit) {
    struct names names = {0}; size_t left = 0;
    (void)agents_ignored(&names, run, head);
    for (size_t i = 0; i < names.count; i++) {
        if ((i && !strcmp(names.items[i], names.items[i - 1])) || !still_there(tree, names.items[i])) continue;
        if (!text) puts(names.items[i]);
        else if (left < limit) hydra_text_format(text, "%s%s", left ? ", " : "", names.items[i]);
        left++;
    }
    names_free(&names);
    return left;
}

/* --- before a command --- */

bool step_note_tree(const struct step *step) {
    /* A build inside a submodule is not a change to the commit. */
    static const char *const changed[] = {"diff", "--name-only", "--no-renames", "--no-ext-diff", "--ignore-submodules=untracked", "HEAD", "--", NULL};
    static const char *const others[] = {"ls-files", "--others", "--exclude-standard", NULL};
    struct names changes = {0}, untracked = {0}; bool good;
    good = names_of_git(&changes, step->tree, STDERR_FILENO, '\n', NULL, changed) && (!changes.count || names_save(&changes, step->attempt, "head-changes")) &&
        names_of_git(&untracked, step->tree, STDERR_FILENO, '\n', NULL, others) &&
        (!untracked.count || f_record_put_number(step->attempt, "head-untracked", (int64_t)untracked.count));
    names_free(&changes); names_free(&untracked);
    return good;
}

/* --- the commit --- */

static bool one_of(const char *text, const char *const list[], size_t count, bool (*same)(const char *text, const char *item)) {
    for (size_t i = 0; i < count; i++) if (same(text, list[i])) return true;
    return false;
}
static bool starts_with(const char *text, const char *start) { return !strncmp(text, start, strlen(start)); }
static bool equal(const char *text, const char *other) { return !strcmp(text, other); }
#define ONE_OF(text, list, same) one_of(text, list, sizeof(list) / sizeof(*(list)), same)
/* Whether a new file looks like a secret by its name: environment files,
 * private keys, key stores, credentials. Narrow on purpose: a match is left
 * out of Hydra's commit, so a broad pattern would drop real work. */
static bool secret(const char *path) {
    static const char *const examples[] = {".example", ".sample", ".template", ".dist"}, *const kinds[] = {".pem", ".key", ".p12", ".pfx", ".jks", ".keystore"},
        *const starts[] = {".env.", "id_rsa", "id_dsa", "id_ecdsa", "id_ed25519", "credentials."}, *const names[] = {".env", "credentials", ".netrc", ".npmrc", ".pypirc"};
    const char *slash = strrchr(path, '/'); char *name = strdup(slash ? slash + 1 : path); bool found;
    if (!name) return true;
    for (char *at = name; *at; at++) *at = (char)tolower((unsigned char)*at);
    found = !ONE_OF(name, examples, ends_with) && (ONE_OF(name, kinds, ends_with) || ONE_OF(name, starts, starts_with) || ONE_OF(name, names, equal));
    free(name);
    return found;
}
/* Unstages new files that look like secrets and lists them in the attempt's
 * "withheld". They stay in the worktree as untracked files, so that hydra land
 * keeps the head instead of removing them, and the review lists them. */
static bool withhold(const struct step *step, int errors) {
    /* A renamed file counts as new under its new name. */
    static const char *const staged[] = {"diff", "--cached", "--name-only", "--no-renames", "--diff-filter=A", "-z", NULL};
    struct names held = {0}; bool good = names_of_git(&held, step->tree, errors, '\0', secret, staged);
    for (size_t i = 0; good && i < held.count; i++) {
        const char *const unstage[] = {"--literal-pathspecs", "rm", "--cached", "-q", "--", held.items[i], NULL};
        good = !git_run(step->tree, errors, unstage);
        for (char *at = held.items[i]; *at; at++) if (*at == '\n') *at = '?';
    }
    good = good && (!held.count || names_save(&held, step->attempt, "withheld"));
    names_free(&held);
    return good;
}
static bool submodule(const char *tree, const char *path) {
    char modules[F_PATH]; const char *const args[] = {"config", "-f", modules, "--get-regexp", "^submodule\\..*\\.path$", NULL}; struct names paths = {0}; bool declared = false;
    if (f_path(modules, sizeof(modules), tree, ".gitmodules")) return false;
    (void)names_of_git(&paths, tree, -1, '\n', NULL, args);
    for (size_t i = 0; i < paths.count && !declared; i++) { const char *value = strchr(paths.items[i], ' '); declared = value && !strcmp(value + 1, path); }
    names_free(&paths);
    return declared;
}
/* ":<old mode> 160000 ...<TAB><path>", unless it was one before. */
static bool new_link(const char *line) { const char *mode = strchr(line, ' '); return mode && starts_with(mode + 1, "160000 ") && !starts_with(line, ":160000 "); }
/* Staged entries that are git repositories of their own and no declared
 * submodules: a commit would hold only their commit IDs, and none of their
 * files. */
static bool no_nested(const struct step *step, FILE *say) {
    static const char *const raw[] = {"-c", "core.quotePath=false", "diff", "--cached", "--raw", "--no-renames", "--ignore-submodules=none", NULL}, *const reset[] = {"reset", "-q", NULL};
    struct names links = {0}; size_t nested = 0; bool good = names_of_git(&links, step->tree, fileno(say), '\n', new_link, raw);
    for (size_t i = 0; good && i < links.count; i++) {
        const char *path = strchr(links.items[i], '\t');
        if (!path || submodule(step->tree, path + 1)) continue;
        if (!nested++) fputs("Hydra cannot commit this step: these directories are Git repositories of their own, so their files would be in no commit of this one:\n", say);
        fprintf(say, "  %s\n", path + 1);
    }
    names_free(&links);
    if (!nested) return good;
    fputs("Remove the .git inside them, or add them as submodules, and run the plan again.\n", say); (void)fflush(say);
    (void)git_run(step->tree, fileno(say), reset);
    return false;
}
/* Commit hooks and signing are not run: the plan's checks verify the work. */
static bool commit_staged(const struct step *step, int errors) {
    char id[64]; struct step_row plan; struct hydra_text title = {0}, body = {0}; char *subject, *text; const char *who[GIT_IDENTITY]; bool done;
    if (!step_row(&plan, step->run.dir, "graph.tsv", "workflow", NULL)) { step_row_free(&plan); return false; }
    f_record_copy(step->run.dir, "run-id", id, sizeof(id));
    hydra_text_format(&title, "Hydra plan %s: %s", plan.field[1], step->id); subject = hydra_text_take(&title);
    step_row_free(&plan);
    hydra_text_format(&body, "Hydra committed what the agent step %s of run %s left in this worktree, so the plan's checks, its review and landing refer to this commit.", step->id, id);
    text = hydra_text_take(&body); git_identity(step->tree, who);
    const char *const args[] = {"-c", "commit.gpgsign=false", who[0], who[1], who[2], who[3], "commit", "--no-verify", "-q", "-m", subject, "-m", text, NULL};
    done = subject && text && !git_run(step->tree, errors, args);
    free(subject); free(text);
    return done;
}
/* Tracked, new and deleted files, as .gitignore allows, except new ones that
 * look like secrets, so that the checks, the review and landing all refer to
 * one commit. A step that changed nothing records the commit as it is. */
bool step_commit(struct step *step, FILE *say) {
    static const char *const add[] = {"add", "-A", NULL}, *const staged[] = {"diff", "--cached", "--quiet", NULL}; int errors = fileno(say);
    if (git_run(step->tree, errors, add) || !no_nested(step, say) || !note_new_ignored(step) || !withhold(step, errors)) return false;
    return (!git_run(step->tree, errors, staged) || commit_staged(step, errors)) && step_offer_commit(step);
}
bool step_offer_commit(const struct step *step) {
    char commit[80], path[F_PATH]; struct stat entry; bool offered;
    if (!git_record_head(step->tree, step->attempt, "commit")) return false;
    if (stat(step->outputs, &entry) || !S_ISDIR(entry.st_mode) || f_path(path, sizeof(path), step->outputs, "commit") || !lstat(path, &entry)) return true;
    f_record_copy(step->attempt, "commit", commit, sizeof(commit));
    offered = f_record_put(step->outputs, "commit", commit);
    return offered;
}
bool step_unchanged(const struct step *step) {
    char before[80], after[80]; const char *const args[] = {"diff", "--quiet", "--no-ext-diff", before, after, "--", NULL};
    f_record_copy(step->record, "start-commit", before, sizeof(before)); f_record_copy(step->attempt, "commit", after, sizeof(after));
    return !git_run(step->tree, STDERR_FILENO, args);
}
static void print_some(const struct names *names, const char *before, size_t cut, size_t most, FILE *out) {
    for (size_t i = 0; i < names->count && i < most; i++) fprintf(out, "%s%s\n", before, names->items[i] + cut);
}
static bool left_out(const char *line) { return starts_with(line, "!! "); }
/* Says why the step failed, and marks the attempt so that the review shows it. */
void step_explain_unchanged(const struct step *step, FILE *say) {
    static const char *const status[] = {"status", "--porcelain", "--ignored", NULL}; struct names names = {0}, answer = {0}; char path[F_PATH];
    if (!step_file(step, "no-changes", path) || wdr_private_touch(path)) return;
    if (f_record_file(step->attempt, "withheld")) {
        fputs("The agent only left files that look like secrets, which Hydra does not commit, so this step has no work to check:\n", say);
        if (names_load(&names, step->attempt, "withheld")) print_some(&names, "  ", 0, 20, say);
        names_free(&names);
        return;
    }
    fputs("The agent finished without changing a file, so there is no work to check or land.\n"
          "Either the work was there already, or something kept the agent from doing it, such as its own settings.\n", say);
    if (names_of_git(&names, step->tree, -1, '\n', left_out, status) && names.count) {
        fputs("Git ignores these files in its worktree, so Hydra does not commit them:\n", say);
        print_some(&names, "  ", 3, 10, say);
    }
    if (names_load(&answer, step->outputs, "summary") && answer.count) { fputs("It answered:\n", say); print_some(&answer, "  ", 0, 10, say); }
    names_free(&names); names_free(&answer);
}
