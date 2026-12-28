#define _XOPEN_SOURCE 700
#include "fleet/centre/centre.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/process.h"
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The longest patch that is passed on; the page says when it was cut. */
#define PATCH_MOST 6291456U

struct names { char **names; size_t count; };
/* Git works on a copy of the index, so the agent's own is never touched. What
 * git complains about goes to the file reason. */
struct compare { char tree[F_PATH], base[128], scratch[F_PATH], reason[F_PATH]; struct git_own own; struct names left; char *patch; size_t length; };

static void names_free(struct names *names) {
    for (size_t i = 0; i < names->count; i++) free(names->names[i]);
    free(names->names); *names = (struct names){0};
}
static bool names_add(struct names *names, const char *name) {
    char **grown = realloc(names->names, (names->count + 1) * sizeof(*grown));
    if (!grown) return false;
    names->names = grown;
    if (!(grown[names->count] = strdup(name))) return false;
    names->count++;
    return true;
}
static bool compare_git(const struct compare *with, struct git *git, const char *const args[]) {
    int errors = open(with->reason, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600); bool open = errors >= 0 && git_open_own(git, with->tree, &with->own, errors, args);
    if (errors >= 0) (void)close(errors);
    return open;
}
/* The files that the copied index does not have; a repository ends with "/". */
static bool untracked(const struct compare *with, struct names *names) {
    struct git git; char *line = NULL; size_t size = 0; bool good = true;
    if (!compare_git(with, &git, (const char *const[]){"-c", "core.quotePath=false", "ls-files", "--others", "--exclude-standard", NULL})) return false;
    while (good && getline(&line, &size, git.out) > 0) { line[strcspn(line, "\n")] = '\0'; good = names_add(names, line); }
    free(line);
    return !git_close(&git) && good;
}
/* A repository without a commit cannot be compared. Git before 2.56 refuses to
 * add one; later ones add it, and every diff fails from then on. */
static bool comparable(const struct compare *with, const char *name) {
    char path[F_PATH]; size_t length = strlen(name);
    if (!length || name[length - 1] != '/' || f_path(path, sizeof(path), with->tree, name)) return true;
    return !git_run(path, -1, (const char *const[]){"rev-parse", "--verify", "-q", "HEAD", NULL});
}
/* New files are in no diff until git knows them, so their names are added. */
static bool add_names(const struct compare *with, const struct names *new) {
    const char **args = calloc(new->count + 6, sizeof(*args)); struct names out = {0}; struct git git; char without[F_PATH + 32]; size_t count = 0; bool good = args;
    if (good) { args[count++] = "add"; args[count++] = "--intent-to-add"; args[count++] = "--ignore-errors"; args[count++] = "--"; args[count++] = "."; }
    for (size_t i = 0; good && i < new->count; i++)
        if (!comparable(with, new->names[i])) good = !f_format(without, sizeof(without), ":(exclude,literal)%.*s", (int)strlen(new->names[i]) - 1, new->names[i]) && names_add(&out, without);
    for (size_t i = 0; good && i < out.count; i++) args[count++] = out.names[i];
    /* What it could not add is named afterwards. */
    if (good && (good = compare_git(with, &git, args))) (void)git_close(&git);
    names_free(&out); free(args);
    return good;
}
static bool patch(struct compare *with) {
    struct git git; bool whole, failed;
    if (!(with->patch = malloc(PATCH_MOST + 1)) || !compare_git(with, &git, (const char *const[]){"-c", "core.quotePath=false", "-c", "diff.noprefix=false", "-c", "diff.mnemonicPrefix=false", "--no-pager",
        "diff", "--no-color", "--no-ext-diff", "--no-textconv", "--find-renames", "--unified=3", "--src-prefix=a/", "--dst-prefix=b/", with->base, "--", NULL})) return false;
    with->length = fread(with->patch, 1, PATCH_MOST + 1, git.out);
    /* The rest is not needed. */
    if (!(whole = with->length <= PATCH_MOST)) (void)kill(git.pid, SIGTERM);
    failed = git_close(&git) != 0;
    return !whole || !failed;
}
static bool compare(struct compare *with) {
    const char *directory = getenv("TMPDIR"); struct names new = {0}; bool good;
    if (f_format(with->scratch, F_PATH, "%s/hydra-tui-diff.XXXXXX", directory && *directory ? directory : "/tmp") || !mkdtemp(with->scratch)) { *with->scratch = '\0'; return false; }
    good = !f_path(with->reason, F_PATH, with->scratch, "reason") && git_own_start(&with->own, with->tree, with->scratch) && untracked(with, &new) && add_names(with, &new) && untracked(with, &with->left) && patch(with);
    names_free(&new);
    return good;
}
static void compare_end(struct compare *with) {
    if (*with->scratch) (void)f_remove_tree(with->scratch);
    names_free(&with->left); free(with->patch);
}

/* The main branch, when the head started on it. */
static void base_name(const struct compare *with) {
    char *remote = git_answer(with->tree, (const char *const[]){"symbolic-ref", "--short", "-q", "refs/remotes/origin/HEAD", NULL}); const char *const names[] = {remote, "main", "master"}, *found = "";
    for (size_t i = 0; !*found && i < 3; i++)
        if (names[i] && *names[i] && !git_run(with->tree, -1, (const char *const[]){"merge-base", "--is-ancestor", with->base, names[i], NULL})) found = names[i];
    puts(!strncmp(found, "origin/", 7) ? found + 7 : found);
    free(remote);
}
static int refuse(const char *why) { printf("ERROR\t%s\n", why); return 0; }
static int refuse_git(const struct compare *with) {
    char reason[111] = ""; FILE *file = *with->reason ? fopen(with->reason, "r") : NULL;
    if (file) { if (!fgets(reason, sizeof(reason), file)) *reason = '\0'; (void)fclose(file); }
    for (char *at = reason; *at; at++) if (*at == '\t') *at = ' ';
    reason[strcspn(reason, "\n")] = '\0';
    printf("ERROR\tgit could not compare the files: %s\n", reason);
    return 0;
}
static bool head_known(const char *branch, struct compare *with) {
    struct f_head head; char instance[64], instances[F_PATH];
    if (!f_head_of_branch(branch, &head)) return false;
    f_record_copy(head.directory, "current-instance", instance, sizeof(instance));
    if (!f_id(instance) || f_path(instances, sizeof(instances), head.directory, "instances") || !f_record_directory(instances, instance)) return false;
    f_record_copy(head.directory, "worktree", with->tree, sizeof(with->tree)); f_record_copy(head.directory, "base-ref", with->base, sizeof(with->base));
    return true;
}
int diff_print(const char *branch) {
    struct compare with = {.length = 0}; char commit[160]; size_t shown;
    puts("HYDRA_DIFF\t1");
    if (!head_known(branch, &with)) return refuse("Hydra has no record of this head");
    f_git_isolate_config();
    if (!*with.tree || !f_record_directory(with.tree, ".")) return refuse("Its worktree is gone; the branch may still hold the work");
    if (f_format(commit, sizeof(commit), "%s^{commit}", with.base) || git_run(with.tree, -1, (const char *const[]){"rev-parse", "--verify", "-q", commit, NULL})) return refuse("The commit it started from is not in this repository");
    if (!compare(&with)) { (void)refuse_git(&with); compare_end(&with); return 0; }
    printf("BASE\t%s\t", with.base); base_name(&with);
    if (with.left.count) printf("LEFT\t%zu\t%s\n", with.left.count, with.left.names[0]);
    shown = with.length > PATCH_MOST ? PATCH_MOST : with.length;
    puts(shown < with.length ? "PATCH\tcut" : "PATCH\twhole");
    (void)fwrite(with.patch, 1, shown, stdout);
    compare_end(&with);
    return 0;
}
