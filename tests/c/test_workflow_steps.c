#define _XOPEN_SOURCE 700
#include "fleet/state/records.h"
#include "fleet/steps/steps.h"
#include <assert.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* What Hydra commits of an agent's work on a plan's head, and what it leaves
 * out: new files that look like secrets, repositories inside the worktree, and
 * what git ignores. */

const char *f_home, *f_hydra;
static char root[F_PATH], tree[F_PATH], run[F_PATH];

static void put(const char *directory, const char *name, const char *text) {
    char path[F_PATH], parent[F_PATH];
    assert(!f_path(path, sizeof(path), directory, name) && !f_copy(parent, sizeof(parent), path));
    *strrchr(parent, '/') = '\0';
    assert(!f_mkdirs(parent) && !f_write(path, text, strlen(text), true));
}
static void expect(const char *directory, const char *name, const char *expected) {
    char path[F_PATH], *text;
    assert(!f_path(path, sizeof(path), directory, name) && (text = f_read(path, F_LIMIT)));
    if (strcmp(text, expected)) fprintf(stderr, "%s holds:\n%sexpected:\n%s", path, text, expected);
    assert(!strcmp(text, expected));
    free(text);
}
/* git with these arguments, the last of which is NULL, in the worktree. */
#define GIT(...) git_worked((const char *const[]){__VA_ARGS__, NULL})
static void git_worked(const char *const args[]) { assert(!git_run(tree, STDERR_FILENO, args)); }
#define GIT_SAYS(expected, ...) git_says(expected, (const char *const[]){__VA_ARGS__, NULL})
static void git_says(const char *expected, const char *const args[]) {
    struct git git; char text[4096]; size_t size;
    assert(git_open(&git, tree, STDERR_FILENO, args));
    size = fread(text, 1, sizeof(text) - 1, git.out); text[size] = '\0';
    assert(!git_close(&git));
    if (strcmp(text, expected)) fprintf(stderr, "git says:\n%sexpected:\n%s", text, expected);
    assert(!strcmp(text, expected));
}
static struct step attempt(const char *number) {
    struct step step = {.run.dir = run, .id = "implement", .does = "agent", .head = "worker", .rest = ""};
    assert(!f_format(step.record, sizeof(step.record), "%s/steps/implement", run) &&
        !f_format(step.attempt, sizeof(step.attempt), "%s/attempt-%s", step.record, number) && !f_mkdirs(step.attempt) && !f_copy(step.tree, sizeof(step.tree), tree));
    return step;
}
static void repository(const char *directory) {
    char path[F_PATH];
    assert(!f_path(path, sizeof(path), tree, directory) && !f_mkdirs(path));
    GIT("init", "-q", directory);
    /* A developer's own list of ignored files often names .env and *.pem. */
    GIT("-C", directory, "config", "core.excludesFile", "/dev/null");
    GIT("-C", directory, "config", "user.name", "Test");
    GIT("-C", directory, "config", "user.email", "test@example.invalid");
    GIT("-C", directory, "config", "commit.gpgSign", "false");
}

static void committed_and_withheld(void) {
    static const char *const secrets[] = {".env", ".env.local", ".netrc", "config/.env.production", "credentials", "credentials.json", "deploy.pem", "id_ed25519.pub", "id_rsa",
        "keys/store.p12", "server.KEY"};
    static const char *const ordinary[] = {".env.example", "config/credentials.example", "docs/keys.md", "keyboard.c", "src/secret_sharing.md", "tests/token_test.sh", "tokenizer.c"};
    struct step step = attempt("1"); char head[80];
    put(tree, "README", "base\n"); put(tree, ".env.tracked", "old\n");
    GIT("add", "."); GIT("commit", "-qm", "base");
    for (size_t i = 0; i < sizeof(secrets) / sizeof(*secrets); i++) put(tree, secrets[i], "private\n");
    for (size_t i = 0; i < sizeof(ordinary) / sizeof(*ordinary); i++) put(tree, ordinary[i], "work\n");
    put(tree, ".env.tracked", "new\n");
    assert(step_commit(&step, stderr));
    GIT_SAYS("Hydra plan add-greeting: implement\n", "log", "-1", "--format=%s");
    GIT_SAYS(".env.example\n.env.tracked\nconfig/credentials.example\ndocs/keys.md\nkeyboard.c\nsrc/secret_sharing.md\ntests/token_test.sh\ntokenizer.c\n",
        "show", "--name-only", "--format=", "HEAD");
    expect(step.attempt, "withheld", ".env\n.env.local\n.netrc\nconfig/.env.production\ncredentials\ncredentials.json\ndeploy.pem\nid_ed25519.pub\nid_rsa\nkeys/store.p12\nserver.KEY\n");
    GIT_SAYS("?? .env\n?? .env.local\n?? .netrc\n?? config/.env.production\n?? credentials\n?? credentials.json\n?? deploy.pem\n?? id_ed25519.pub\n?? id_rsa\n?? keys/\n?? server.KEY\n",
        "status", "--porcelain");
    f_record_copy(step.attempt, "commit", head, sizeof(head));
    git_says("", (const char *const[]){"diff", head, "HEAD", NULL});
    /* A step that leaves only a secret commits nothing and records the head. */
    step = attempt("2");
    assert(step_commit(&step, stderr));
    expect(step.attempt, "withheld", ".env\n.env.local\n.netrc\nconfig/.env.production\ncredentials\ncredentials.json\ndeploy.pem\nid_ed25519.pub\nid_rsa\nkeys/store.p12\nserver.KEY\n");
    GIT_SAYS("2\n", "rev-list", "--count", "HEAD");
    GIT("clean", "-qfd");
}
/* A tracked example that became a real secret, and a name git would quote. */
static void renamed_to_secret(void) {
    struct step step = attempt("3");
    put(tree, ".env.example", "KEY=\nHOST=example\nPORT=1\nUSER=x\nMODE=y\n");
    GIT("add", "."); GIT("commit", "-qm", "example"); GIT("mv", ".env.example", ".env");
    put(tree, ".env", "KEY=real\nHOST=example\nPORT=1\nUSER=x\nMODE=y\n"); put(tree, "a \"quoted\" name.pem", "private\n");
    assert(step_commit(&step, stderr));
    GIT_SAYS("D\t.env.example\n", "show", "--name-status", "--format=", "HEAD");
    expect(step.attempt, "withheld", ".env\na \"quoted\" name.pem\n");
}
/* A repository the agent made inside the worktree would be committed as a bare
 * link, its files lost with the worktree. */
static void nested_repository(void) {
    struct step step = attempt("4"); char path[F_PATH], *before, *after; FILE *say = tmpfile(); char said[1024]; size_t size;
    static const char *const head[] = {"rev-parse", "HEAD", NULL};
    repository("dep"); put(tree, "dep/lib.txt", "lib\n");
    GIT("-C", "dep", "add", "."); GIT("-C", "dep", "commit", "-qm", "lib");
    assert(say && (before = git_answer(tree, head)) && !step_commit(&step, say) && (after = git_answer(tree, head)) && !strcmp(before, after));
    assert(!fseek(say, 0, SEEK_SET)); size = fread(said, 1, sizeof(said) - 1, say); said[size] = '\0';
    assert(strstr(said, "\n  dep\n") && !f_path(path, sizeof(path), tree, "dep") && !f_remove_tree(path));
    free(before); free(after); (void)fclose(say);
}
/* Files .gitignore keeps out of the commit are named, if they are new and in
 * no tool's cache; a directory that is all new as one. */
static void ignored_files(void) {
    struct step step = attempt("5");
    put(tree, "build/old", "old\n"); put(tree, ".gitignore", "build/\nlib/\nnode_modules/\n");
    assert(step_note_ignored(&step));
    expect(step.record, "ignored-before", "build/old\n");
    put(tree, "lib/m.py", "code\n"); put(tree, "lib/n.py", "code\n"); put(tree, "build/new", "result\n"); put(tree, "node_modules/x/index.js", "x\n");
    assert(step_commit(&step, stderr));
    expect(step.attempt, "ignored", "build/new\nlib/\n");
}
/* A schema 1 plan may name the input that holds a step's prompt. */
static void fix_prompt(void) {
    struct step step = attempt("6");
    put(run, "graph.tsv", "profile_args\timplement\t-\tinstructions\tsummary\n");
    assert(!f_path(step.inputs, sizeof(step.inputs), step.attempt, "inputs"));
    put(step.inputs, "instructions", "fix it\n"); put(step.inputs, "review", "it is bad\n");
    assert(step_fix_start(&step));
    expect(step.attempt, "fix-prompt", "fix it\n\nThe review:\nit is bad\n\n");
}
/* A signal while the worker reads from git, a cancellation or the end of a
 * child, does not cut the answer short. */
static void interrupted(void) {
    static const char *const head[] = {"rev-parse", "HEAD", NULL}, *const signals[] = {"CHLD", "TERM"};
    const char *path = getenv("PATH"); char *real, *before = git_answer(tree, head), *answer, tools[F_PATH], script[F_PATH + 128], search[2 * F_PATH];
    assert(path && before && (real = strdup(path)) && !f_path(tools, sizeof(tools), root, "tools"));
    for (size_t i = 0; i < 2; i++) {
        assert(!f_format(script, sizeof(script), "#!/bin/sh\nkill -%s $PPID\nsleep 0.1\nPATH='%s' exec git \"$@\"\n", signals[i], real));
        put(tools, "git", script);
        assert(!f_path(script, sizeof(script), tools, "git") && !chmod(script, 0700) && !f_format(search, sizeof(search), "%s:%s", tools, real) && !setenv("PATH", search, 1));
        step_trap();
        answer = git_answer(tree, head);
        assert(answer && !strcmp(answer, before) && step_cancelled() == (i == 1));
        free(answer);
        assert(!setenv("PATH", real, 1));
    }
    (void)signal(SIGTERM, SIG_DFL); (void)signal(SIGINT, SIG_DFL); (void)signal(SIGHUP, SIG_DFL);
    free(real); free(before);
}
int main(void) {
    const char *tmp = getenv("TMPDIR");
    assert(!f_format(root, sizeof(root), "%s/hydra-steps-test.XXXXXX", tmp && *tmp ? tmp : "/tmp") && mkdtemp(root) && !f_path(tree, sizeof(tree), root, "worker") && !f_mkdirs(tree) && !f_path(run, sizeof(run), root, "run"));
    f_home = root; f_hydra = "hydra";
    repository(".");
    put(run, "graph.tsv", "workflow\tadd-greeting\n"); put(run, "run-id", "run_1\n");
    committed_and_withheld(); renamed_to_secret(); nested_repository(); ignored_files(); fix_prompt(); interrupted();
    assert(!f_remove_tree(root));
    puts("workflow steps: the commit of an agent's work, withheld secrets, nested repositories, ignored files, a fix's prompt and signals while git answers passed");
    return 0;
}
