#define _XOPEN_SOURCE 700
#include "fleet/claims/claims.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/support/git.h"
#include "fleet/support/parallel.h"
#include <fnmatch.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define OID 72
struct pair { struct subject left, right; char scratch[F_PATH]; struct f_names both; };

/* --- findings, said as they are found --- */

struct findings { bool json, any; };
static void say(struct findings *findings, const char *kind, const char *path) {
    if (!findings->json) printf("%s\t%s\n", kind, path);
    else { printf("%s{\"kind\":\"%s\",\"path\":", findings->any ? "," : "", kind); f_print_json(path); putchar('}'); }
    findings->any = true;
}

/* --- claims --- */

/* What two patterns surely share: the same one, or one that lies in the other,
 * as src/api/ lies in src/. */
static const char *shared(const char *left, const char *right) {
    if (!strcmp(left, right) || !fnmatch(left, right, 0)) return right;
    return fnmatch(right, left, 0) ? NULL : left;
}
struct claim { char *owner, *pattern, *access; int64_t expires; };
static void claim_free(struct claim *claim) { free(claim->owner); free(claim->pattern); free(claim->access); }
static bool claim_load(struct claim *claim, const char *directory, const char *id) {
    char path[F_PATH];
    if (f_path(path, sizeof(path), directory, id)) { *claim = (struct claim){0}; return false; }
    *claim = (struct claim){f_record_text(path, "owner-head"), f_record_text(path, "path-pattern"), f_record_text(path, "access"), f_record_number(path, "expires-at")};
    return claim->owner && claim->pattern && claim->access && (!claim->expires || claim->expires > (int64_t)time(NULL));
}
static bool of(const struct claim *claim, const struct subject *subject) { return claim->owner && claim->pattern && claim->access && !strcmp(claim->owner, subject->head.id); }
static bool claimed_by_both(const struct pair *pair, const struct claim *claims, size_t count, struct f_names *found) {
    for (size_t a = 0; a < count; a++) for (size_t b = 0; of(&claims[a], &pair->left) && b < count; b++) {
        const char *common = of(&claims[b], &pair->right) ? shared(claims[a].pattern, claims[b].pattern) : NULL;
        if (common && (!strcmp(claims[a].access, "write") || !strcmp(claims[b].access, "write")) && !names_add(found, common)) return false;
    }
    names_order(found);
    return true;
}
static bool look_at_claims(const struct pair *pair, struct f_names *found) {
    char directory[F_PATH], project[64], path[F_PATH]; struct f_names names = {0}; struct claim *claims = NULL; size_t count = 0; bool good;
    good = f_project_directory(directory, project) && !f_path(path, sizeof(path), directory, "claims") && f_names_load(&names, path, "claim_") && (claims = calloc(names.count + 1, sizeof(*claims)));
    for (size_t i = 0; good && i < names.count; i++) if (claim_load(&claims[count], path, names.names[i])) count++; else claim_free(&claims[count]);
    good = good && claimed_by_both(pair, claims, count, found);
    for (size_t i = 0; i < count; i++) claim_free(&claims[i]);
    free(claims); f_names_free(&names);
    return good;
}

/* --- files that both change --- */

static bool copy_stream(FILE *from, const char *path) {
    char bytes[65536]; size_t count; FILE *to = fopen(path, "w"); bool good = to != NULL;
    while (good && (count = fread(bytes, 1, sizeof(bytes), from))) good = fwrite(bytes, 1, count, to) == count;
    good = good && !ferror(from);
    return to && !fclose(to) && good;
}
/* A file that a head deleted merges as an empty one, and so does one that the
 * base has not. */
static bool put_work(const struct subject *subject, const char *name, const char *path) {
    char file[F_PATH]; struct stat info; FILE *from; bool good;
    if (f_path(file, sizeof(file), subject->worktree, name) || stat(file, &info) || !S_ISREG(info.st_mode)) from = fopen("/dev/null", "r"); else from = fopen(file, "r");
    good = from && copy_stream(from, path);
    if (from) (void)fclose(from);
    return good;
}
static bool put_base(const struct subject *subject, const char *name, const char *path) {
    struct hydra_text text = {0}; char *object; struct git git; bool good, there;
    hydra_text_format(&text, "%s:%s", subject->base, name);
    if (!(object = hydra_text_take(&text))) return false;
    good = git_open(&git, subject->worktree, -1, (const char *const[]){"show", object, NULL});
    if (good) { good = copy_stream(git.out, path); there = !git_close(&git); if (good && !there) good = !truncate(path, 0); }
    free(object);
    return good;
}
static bool same(const char *left, const char *right) {
    char a[65536], b[65536]; FILE *one = fopen(left, "r"), *two = fopen(right, "r"); bool equal = one && two; size_t count = 1;
    while (equal && count) { count = fread(a, 1, sizeof(a), one); equal = fread(b, 1, sizeof(b), two) == count && !memcmp(a, b, count); }
    if (one) (void)fclose(one);
    if (two) (void)fclose(two);
    return equal;
}
/* Git's status is the number of conflicts, or 255 for a file that it cannot
 * merge, such as a binary: neither merges by itself. NULL when nobody knows. */
static json_object *will_conflict(void *context, size_t item) {
    const struct pair *pair = context; const char *name = pair->both.names[item]; char left[F_PATH], base[F_PATH], right[F_PATH]; json_object *answer;
    if (f_format(left, sizeof(left), "%s/%zu.left", pair->scratch, item) || f_format(base, sizeof(base), "%s/%zu.base", pair->scratch, item) || f_format(right, sizeof(right), "%s/%zu.right", pair->scratch, item) ||
        !put_work(&pair->left, name, left) || !put_work(&pair->right, name, right) || !put_base(&pair->left, name, base)) return NULL;
    answer = json_object_new_object();
    json_object_object_add(answer, "conflicts", json_object_new_boolean(!same(left, right) && git_run(NULL, -1, (const char *const[]){"merge-file", "-p", left, base, right, NULL})));
    return answer;
}
static bool changed_by_both(struct pair *pair) {
    struct f_names left, right = {0}; size_t at = 0; bool good = changed_files(&left, &pair->left) && changed_files(&right, &pair->right);
    for (size_t i = 0; good && i < left.count; i++) {
        while (at < right.count && strcmp(right.names[at], left.names[i]) < 0) at++;
        if (at < right.count && !strcmp(right.names[at], left.names[i])) good = names_add(&pair->both, left.names[i]);
    }
    f_names_free(&left); f_names_free(&right);
    return good;
}
/* For each of them whether it conflicts; NULL when nobody knows of one. */
static json_object *look_at_files(struct pair *pair) {
    json_object *answers = f_parallel(pair->both.count, 8, 64, will_conflict, pair); bool good = answers != NULL;
    for (size_t i = 0; good && i < pair->both.count; i++) good = json_object_array_get_idx(answers, i) != NULL;
    if (good) return answers;
    json_object_put(answers);
    return NULL;
}
static void say_files(const struct pair *pair, json_object *conflicting, struct findings *findings) {
    for (size_t i = 0; i < pair->both.count; i++) {
        json_object *conflicts;
        say(findings, "overlap", pair->both.names[i]);
        if (json_object_object_get_ex(json_object_array_get_idx(conflicting, i), "conflicts", &conflicts) && json_object_get_boolean(conflicts)) say(findings, "predicted-conflict", pair->both.names[i]);
    }
}

/* --- commits --- */

static bool answer(const char *tree, const char *const args[], char oid[OID]) {
    char *line = git_answer(tree, args); bool good = line && !f_copy(oid, OID, line);
    free(line);
    return good;
}
static bool names_of(const char *tree, const char *const args[], struct f_names *names, int *status) {
    struct git git; bool good;
    if (!git_open(&git, tree, -1, args)) return false;
    good = names_read(names, git.out);
    *status = git_close(&git);
    return good;
}
/* The file that a line such as "  our    100644 <object> <path>" names. */
static bool names_file(const char *line, char **path) {
    static const char *const sides[] = {"  base ", "  our ", "  their "}; char mode[16], oid[OID];
    for (size_t i = 0; i < 3; i++) {
        int end = 0; const char *rest = line + strlen(sides[i]);
        if (strncmp(line, sides[i], strlen(sides[i])) || sscanf(rest, "%15s %71s %n", mode, oid, &end) != 2 || !end) continue;
        free(*path); *path = strdup(rest + end);
        return *path != NULL;
    }
    return true;
}
/* Git before 2.38 says what a merge would look like, but not its conflicts:
 * they are the files with conflict markers. */
static bool conflicts_by_markers(const char *tree, const char *const commits[3], struct f_names *found) {
    struct git git; char *line = NULL, *path = NULL; size_t size = 0; bool good = true;
    if (!git_open(&git, tree, -1, (const char *const[]){"-c", "core.quotePath=false", "merge-tree", commits[0], commits[1], commits[2], NULL})) return false;
    while (good && getline(&line, &size, git.out) > 0) {
        line[strcspn(line, "\n")] = '\0';
        /* The files of the next part come after its title. */
        if (*line >= 'a' && *line <= 'z') { free(path); path = NULL; }
        good = names_file(line, &path) && (!path || strncmp(line, "+<<<<<<< ", 9) || names_add(found, path));
    }
    free(line); free(path);
    return !git_close(&git) && good;
}
static bool conflicts(const char *tree, const char *const commits[3], struct f_names *found) {
    struct f_names names = {0}; int status = 0;
    bool good = names_of(tree, (const char *const[]){"merge-tree", "--write-tree", "-z", "--name-only", "--no-messages", commits[1], commits[2], NULL}, &names, &status);
    /* The first is the tree of the merge. */
    for (size_t i = 1; good && status == 1 && i < names.count; i++) good = names_add(found, names.names[i]);
    f_names_free(&names);
    return good && (status == 0 || status == 1 || conflicts_by_markers(tree, commits, found));
}
static bool look_at_commits(const struct pair *pair, struct f_names *found) {
    static const char *const head[] = {"rev-parse", "HEAD", NULL}, *const unmerged[] = {"diff", "--name-only", "--diff-filter=U", "-z", "--", NULL};
    const char *left = pair->left.worktree, *right = pair->right.worktree; char base[OID], ours[OID], theirs[OID]; const char *const commits[3] = {base, ours, theirs}; int status;
    bool good = answer(left, head, ours) && answer(right, head, theirs) && answer(left, (const char *const[]){"merge-base", ours, theirs, NULL}, base) &&
        conflicts(left, commits, found) && names_of(left, unmerged, found, &status) && !status && names_of(right, unmerged, found, &status) && !status;
    names_order(found);
    return good;
}

/* --- all of it --- */

static void say_all(struct findings *findings, const char *kind, const struct f_names *paths) { for (size_t i = 0; i < paths->count; i++) say(findings, kind, paths->names[i]); }
static void say_pair(const struct pair *pair, const struct f_names *claims, json_object *conflicting, const struct f_names *observed) {
    struct findings findings = {.json = pair->left.by.json};
    if (findings.json) {
        fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"collision\",\"data\":{\"left\":", stdout); f_print_json(pair->left.branch);
        fputs(",\"right\":", stdout); f_print_json(pair->right.branch); fputs(",\"findings\":[", stdout);
    }
    say_all(&findings, "claim", claims); say_files(pair, conflicting, &findings); say_all(&findings, "observed-conflict", observed);
    if (findings.json) puts("]}}"); else if (!findings.any) puts("No claim, overlap, predicted conflict, or observed conflict found");
}
static int compare(struct pair *pair) {
    struct f_names claims = {0}, observed = {0}; json_object *conflicting = NULL;
    bool good = look_at_claims(pair, &claims) && changed_by_both(pair) && look_at_commits(pair, &observed) && (conflicting = look_at_files(pair));
    if (good) say_pair(pair, &claims, conflicting, &observed); else (void)f_say_no(&pair->left.by, "git_failed", "run git status in both worktrees", "collision comparison failed");
    json_object_put(conflicting); f_names_free(&claims); f_names_free(&observed); f_names_free(&pair->both);
    return good ? 0 : 1;
}
static bool scratch_make(struct pair *pair) {
    const char *directory = getenv("TMPDIR");
    return (!f_format(pair->scratch, F_PATH, "%s/hydra-collision.XXXXXX", directory && *directory ? directory : "/tmp") && mkdtemp(pair->scratch)) || f_say_failed(&pair->left.by);
}
int collision_command(int argc, char **argv) {
    static struct pair pair = {.left = {.by = {.command = "collision"}}}; struct f_caller *by = &pair.left.by; int status;
    f_caller_json(by, &argc, argv);
    pair.right.by = *by;
    if (argc != 2 || !*argv[0] || !*argv[1]) return f_say_no(by, "invalid_input", "run hydra collision <left> <right> --json", argc > 2 ? "too many heads" : "two heads are required") ? 0 : 1;
    if (!subject_load(&pair.left, argv[0]) || !subject_load(&pair.right, argv[1])) return 1;
    if (!strcmp(pair.left.head.id, pair.right.head.id)) return f_say_no(by, "invalid_input", "choose two distinct active heads", "a head cannot be compared with itself") ? 0 : 1;
    if (!scratch_make(&pair)) return 1;
    status = compare(&pair);
    (void)f_remove_tree(pair.scratch);
    return status;
}
