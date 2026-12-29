/* The diff page: reading git's output, moving through it, and notes that stay
 * on their lines while the agent goes on (src/tui/diff_*.c). */
#include "../../src/tui/diff_page.h"
#include "../../src/tui/diff.h"
#include "../../src/tui/loop.h"
#include "../../src/tui/observations.h"
#include "../../src/tui/work.h"

static int failures;
static void check(bool ok, const char *name) {
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    failures += !ok;
}

#define HEAD "HYDRA_DIFF\t1\nBASE\t0123456789abcdef\tmain\nPATCH\twhole\n"

static struct diff *parse(const char *text) { return diff_parse(strdup(text), strlen(text)); }

static bool reads(const struct diff *d, size_t line, enum diff_kind kind, int before, int after, const char *text) {
    const struct diff_line *l = &d->lines[line];
    return line < d->line_count && l->kind == kind && l->before == before && l->after == after &&
        l->length == strlen(text) && !memcmp(d->text + l->text, text, l->length);
}

/* ---- reading --------------------------------------------------------------- */

static void test_lines(void) {
    struct diff *d = parse(HEAD
        "diff --git a/lib/a.sh b/lib/a.sh\nindex 1..2 100644\n--- a/lib/a.sh\n+++ b/lib/a.sh\n"
        "@@ -10,4 +10,4 @@ run() {\n one\n-- gone\n-++ kept 1\n+++ kept 2\n+++ b/other\n two\n"
        "@@ -30 +30,0 @@\n-last\n\\ No newline at end of file\n");
    check(d && d->file_count == 1U && d->added == 2U && d->removed == 3U && d->files[0].changes == 2U, "files, counts and changes are read");
    check(d && !strcmp(d->files[0].path, "lib/a.sh") && !strcmp(d->base_name, "main"), "content that looks like a header is content");
    check(d && reads(d, 0, DIFF_GAP, 9, 0, "run() {") && reads(d, 1, DIFF_CONTEXT, 10, 10, "one") && reads(d, 2, DIFF_REMOVED, 11, 0, "- gone") &&
          reads(d, 4, DIFF_ADDED, 0, 11, "++ kept 2") && reads(d, 5, DIFF_ADDED, 0, 12, "++ b/other") && reads(d, 6, DIFF_CONTEXT, 13, 13, "two"),
          "lines have their numbers on both sides");
    check(d && reads(d, 7, DIFF_GAP, 16, 0, "") && reads(d, 8, DIFF_REMOVED, 30, 0, "last") && d->lines[9].kind == DIFF_NOTICE, "unchanged lines between hunks are counted");
    diff_free(d);
}

static void test_files(void) {
    struct diff *d = parse(HEAD
        "diff --git a/new file.c b/new file.c\nnew file mode 100644\nindex 0..1\n--- /dev/null\n+++ b/new file.c\t\n@@ -0,0 +1,2 @@\n+a\n+b\n"
        "diff --git a/old.c b/old.c\ndeleted file mode 100644\nindex 1..0\n--- a/old.c\n+++ /dev/null\n@@ -1 +0,0 @@\n-x\n"
        "diff --git a/a.c b/b.c\nsimilarity index 100%\nrename from a.c\nrename to b.c\n"
        "diff --git a/p.png b/p.png\nindex 1..2\nBinary files a/p.png and b/p.png differ\n");
    check(d && d->file_count == 4U && !strcmp(d->files[0].path, "new file.c") && d->files[0].status == 'A' && d->files[0].count == 2U, "a new file, its name with a blank");
    check(d && !strcmp(d->files[1].path, "old.c") && d->files[1].status == 'D' && d->files[1].removed == 1U, "a deleted file");
    check(d && !strcmp(d->files[2].path, "b.c") && d->files[2].status == 'R' && reads(d, d->files[2].first, DIFF_NOTICE, 0, 0, "rename from a.c"), "a renamed file");
    check(d && !strcmp(d->files[3].path, "p.png") && reads(d, d->files[3].first, DIFF_NOTICE, 0, 0, "Binary file"), "a binary file");
    diff_free(d);
}

static void test_empty_files(void) {
    struct diff *d = parse("HYDRA_DIFF\t1\nBASE\t0123\tmain\nLEFT\t2\tsub/\nPATCH\twhole\n"
        "diff --git a/__init__.py b/__init__.py\nnew file mode 100644\nindex 0..e69de29\n"
        "diff --git a/old b/old\ndeleted file mode 100644\nindex e69de29..0\n"
        "diff --git a/x b/x\n--- a/x\n+++ b/x\n@@ -1 +1 @@\n-a\n+b\n");
    check(d && d->file_count == 3U && d->files[0].status == 'A' && reads(d, 0, DIFF_NOTICE, 0, 0, "New empty file"), "a new empty file has a row");
    check(d && d->files[1].status == 'D' && reads(d, 1, DIFF_NOTICE, 0, 0, "Empty file, deleted") && d->files[2].first == 2U && d->files[2].count == 2U,
          "and so has one that is gone");
    check(d && d->left == 2U && !strcmp(d->left_name, "sub/"), "what git left out is known");
    diff_free(d);
}

static void test_quoted_names(void) {
    struct diff *d = parse(HEAD
        "diff --git \"a/say \\\"hi\\\".c\" \"b/say \\\"hi\\\".c\"\nindex 1..2\n--- \"a/say \\\"hi\\\".c\"\n+++ \"b/say \\\"hi\\\".c\"\n@@ -1 +1 @@\n-a\n+b\n"
        "diff --git \"a/back\\\\slash\" \"b/back\\\\slash\"\ndeleted file mode 100644\n--- \"a/back\\\\slash\"\n+++ /dev/null\n@@ -1 +0,0 @@\n-x\n"
        "diff --git \"a/one\\001\" \"b/one\\001\"\nold mode 100644\nnew mode 100755\n"
        "diff --git a/plain \"b/tab\\there\"\nsimilarity index 100%\nrename from plain\nrename to \"tab\\there\"\n");
    check(d && d->file_count == 4U && !strcmp(d->files[0].path, "say \"hi\".c") && !strcmp(d->files[1].path, "back\\slash"), "names git quotes are read as they are");
    check(d && !strcmp(d->files[2].path, "one\001") && !strcmp(d->files[3].path, "tab\there") && d->files[3].status == 'R', "control characters too");
    diff_free(d);
}

static void test_bounds(void) {
    static const char *const refused[] = {"", "HYDRA_DIFF\t2\n", "HYDRA_DIFF\t1\n", "HYDRA_DIFF\t1\nPATCH\twhole\n"};
    struct diff *d;
    size_t i;
    bool ok = true;
    for (i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) { d = parse(refused[i]); ok = ok && !d; diff_free(d); }
    check(ok, "text that is not a diff document is refused");
    d = parse("HYDRA_DIFF\t1\nERROR\tIts worktree is gone\n");
    check(d && !strcmp(d->error, "Its worktree is gone"), "a refusal is kept to be shown");
    diff_free(d);
    d = parse(HEAD);
    check(d && !d->line_count && !d->file_count && diff_file_of(d, 0) == 0, "no changes are no files");
    diff_free(d);
    d = parse("HYDRA_DIFF\t1\nBASE\t0\t\nPATCH\tcut\ndiff --git a/x b/x\n--- a/x\n+++ b/x\n@@ -1,9 +1,9 @@\n on");
    check(d && d->cut && d->line_count == 1U && d->files[0].count == 1U, "a patch cut in the middle of a hunk");
    diff_free(d);
}

static void test_marks(void) {
    struct diff *d = parse(HEAD "diff --git a/x b/x\n--- a/x\n+++ b/x\n@@ -1,3 +1,3 @@\n-say(\"caf\xc3\xa9\", 1);\n+say(\"caf\xc3\xa8\", 1);\n c\n-alpha\n+zzz\n");
    check(d && d->lines[0].mark == 8U && d->lines[0].marked == 2U && d->lines[1].marked == 2U, "the changed part is whole characters");
    check(d && !d->lines[3].marked && !d->lines[4].marked, "lines with little in common are marked as a whole");
    diff_free(d);
}

static void test_locate(void) {
    struct diff *d = parse(HEAD "diff --git a/x b/x\n--- a/x\n+++ b/x\n@@ -1,1 +1,5 @@\n+end\n+a\n+end\n+b\n end\n");
    check(d && diff_locate(d, "x", false, 3, "end") == 2U && diff_locate(d, "x", false, 90, "end") == 4U && diff_locate(d, "x", true, 1, "end") == 4U,
          "a line is found by its text, the nearest first");
    check(d && diff_locate(d, "y", false, 3, "end") == SIZE_MAX && diff_locate(d, "x", false, 3, "en") == SIZE_MAX, "another file or text is not found");
    diff_free(d);
}

/* ---- the page ---------------------------------------------------------------- */

struct fixture { struct app *app; char directory[64], record[128]; };

static bool open_page(struct fixture *f, const char *document) {
    struct head *h;
    char path[256];
    f->app = calloc(1U, sizeof(*f->app));
    copy_text(f->directory, sizeof(f->directory), "/tmp/hydra-diff.XXXXXX");
    if (!f->app || !mkdtemp(f->directory)) return false;
    snprintf(path, sizeof(path), "%s/instances", f->directory); (void)mkdir(path, 0700);
    snprintf(path, sizeof(path), "%s/instances/i1", f->directory); (void)mkdir(path, 0700);
    snprintf(f->record, sizeof(f->record), "%s/diff-notes", f->directory);
    f->app->cols = 140; f->app->rows = 40; f->app->view = 7; f->app->running = true; f->app->theme = 1;
    f->app->model.head_count = 1U;
    h = &f->app->model.heads[0];
    copy_text(h->branch, sizeof(h->branch), "feature-one");
    copy_text(h->source, sizeof(h->source), f->directory);
    copy_text(h->instance, sizeof(h->instance), "i1");
    return diff_page_load(f->app, "feature-one", document);
}

static void close_page(struct fixture *f) {
    char path[256];
    (void)unlink(f->record);
    snprintf(path, sizeof(path), "%s/instances/i1", f->directory); (void)rmdir(path);
    snprintf(path, sizeof(path), "%s/instances", f->directory); (void)rmdir(path);
    (void)rmdir(f->directory);
    diff_destroy(f->app);
    native_workspace_destroy(f->app);
    native_observations_destroy(f->app);
    frame_free(f->app);
    free(f->app);
}

static void keys(struct app *app, const char *text) { for (; *text; text++) headless_key(app, *text); }

static bool on(const struct app *app, const char *text) {
    const struct diff_line *l = &app->diff->diff->lines[app->diff->cursor];
    return l->length == strlen(text) && !memcmp(app->diff->diff->text + l->text, text, l->length);
}

static bool reload(struct app *app, const char *text) {
    char path[] = "/tmp/hydra-diff-next.XXXXXX";
    int fd = mkstemp(path);
    bool ok = fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text) && close(fd) == 0 && diff_page_load(app, "feature-one", path);
    (void)unlink(path);
    return ok;
}

/* A line longer than the page: it wraps, the next line comes after its last
 * row, and its width is measured once however often it is drawn. */
static void test_long_line(const char *document) {
    static char text[8192];
    struct fixture f;
    struct diff_line *l;
    size_t used = (size_t)snprintf(text, sizeof(text), "%s", HEAD "diff --git a/x.c b/x.c\n--- a/x.c\n+++ b/x.c\n@@ -1 +1,2 @@\n-a\n+");
    size_t i;
    bool ok;
    for (i = 0; i < 1000U; i++) used += (size_t)snprintf(text + used, sizeof(text) - used, "%s", i % 10U ? "x" : "\xe4\xb8\xad");
    snprintf(text + used, sizeof(text) - used, "\n+end\n");
    ok = open_page(&f, document) && reload(f.app, text);
    if (ok) render(f.app, 0U, true);
    l = ok ? &f.app->diff->diff->lines[1] : NULL;
    check(ok && l->columns == 1101U && f.app->diff->diff->lines[2].columns == 4U, "a long line's columns are kept, wide characters counted as two");
    if (ok) { l->columns = 11U; render(f.app, 0U, true); }
    check(ok && l->columns == 11U, "and not counted again for the next frame");
    close_page(&f);
}

static void test_moving(const char *document) {
    struct fixture f;
    struct native_diff *p;
    bool ok = open_page(&f, document);
    check(ok && f.app->view == VIEW_DIFF && !strcmp(diff_file_now(f.app->diff)->path, "docs/USAGE.md"), "the page opens on the first change");
    if (!ok) return;
    p = f.app->diff;
    keys(f.app, "]]");
    check(!strcmp(diff_file_now(p)->path, "lib/cmd_kill.sh") && diff_change_number(p->diff, p->cursor) == 1U, "] shows the next file from its first change");
    keys(f.app, "nn");
    check(on(f.app, "    if [ \"$_ck_dry_run\" = 1 ]; then"), "n goes to the next change");
    keys(f.app, "n");
    check(!strcmp(diff_file_now(p)->path, "tests/test_kill.sh"), "n goes on into the next file");
    keys(f.app, "pkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk");
    check(!strcmp(diff_file_now(p)->path, "lib/cmd_kill.sh") && p->diff->lines[p->cursor].kind != DIFF_GAP, "the arrows stay in the file and skip what is left out");
    keys(f.app, " ");
    check(!strcmp(diff_file_now(p)->path, "tests/test_kill.sh"), "a file marked seen gives way to the next");
    keys(f.app, "   ");
    check(p->seen_count == 4U, "every file can be seen");
    keys(f.app, "\033");
    check(f.app->view == 7, "Esc goes back to Work");
    close_page(&f);
}

#define NEXT(lines) HEAD "diff --git a/x b/x\n--- a/x\n+++ b/x\n" lines

static void test_notes(const char *document) {
    struct fixture f;
    struct native_diff *p;
    char *message;
    bool ok = open_page(&f, document) && reload(f.app, NEXT("@@ -1,2 +1,3 @@\n a\n-b\n+  two\n+three\n"));
    check(ok, "a new reading takes the place of the last");
    if (!ok) return;
    p = f.app->diff;
    p->cursor = 2U;
    keys(f.app, "cq1:?\nline\\\r");
    check(p->note_count == 1U && !strcmp(p->notes[0].text, "q1:?\nline\\") && !p->writing && f.app->running && f.app->view == VIEW_DIFF,
          "a note takes every key as text, ctrl+j as a new line");
    keys(f.app, "cnot this\033");
    check(!strcmp(p->notes[0].text, "q1:?\nline\\"), "Esc leaves the note as it was");
    keys(f.app, "jcsecond\r");
    message = diff_notes_message(p);
    check(message && !strcmp(message, "I reviewed the changes on feature-one. My notes:\n\n1. x:2\n   > two\n   q1:?\n   line\\\n\n2. x:3\n   > three\n   second\n"),
          "the message names each line and quotes it");
    free(message);
    ok = reload(f.app, NEXT("@@ -1,2 +1,4 @@\n a\n-b\n+zero\n+  two\n+three\n"));
    check(ok && p->notes[0].line == 3U && p->notes[0].number == 3 && on(f.app, "three"), "notes and cursor move with their lines");
    diff_notes_clear(p);
    copy_text(f.app->model.heads[0].instance, sizeof(f.app->model.heads[0].instance), "i2");
    diff_notes_read(p, &f.app->model.heads[0]);
    copy_text(f.app->model.heads[0].instance, sizeof(f.app->model.heads[0].instance), "i1");
    check(p->note_count == 2U && !strcmp(p->notes[0].text, "q1:?\nline\\") && !strcmp(p->notes[0].quote, "  two"), "notes are there again after Hydra and the agent restarted");
    diff_notes_place(p);
    p->notes[1].sent = true;
    ok = reload(f.app, NEXT("@@ -1,2 +1,2 @@\n a\n-b\n+one\n"));
    check(ok && p->note_count == 1U && p->notes[0].line == 0U, "a sent note goes with its line; one not sent stays at the top of its file");
    keys(f.app, "kkkkkx");
    check(!p->note_count, "x removes a note");
    close_page(&f);
}

/* Notes are sent once the agent's terminal has them, not before. */
static void test_leaving(const char *document) {
    struct fixture f;
    bool ok = open_page(&f, document) && reload(f.app, NEXT("@@ -1 +1,2 @@\n-a\n+b\n+c\n"));
    check(ok, "a page to write on");
    if (!ok) return;
    f.app->diff->cursor = 0;
    keys(f.app, "cfirst\rjcsecond\r");
    f.app->diff->notes[0].leaving = true;
    diff_notes_typed(f.app, "feature-one");
    check(f.app->diff->note_count == 2U && f.app->diff->notes[0].sent && !f.app->diff->notes[1].sent, "only the notes that were typed are sent");
    keys(f.app, "jcthird\r");
    f.app->diff->notes[1].leaving = true;
    (void)diff_notes_write(f.app->diff, &f.app->model.heads[0]);
    keys(f.app, "c, changed\r");
    copy_text(f.app->diff->branch, TEXT, "another");
    diff_notes_typed(f.app, "feature-one");
    copy_text(f.app->diff->branch, TEXT, "feature-one");
    diff_notes_read(f.app->diff, &f.app->model.heads[0]);
    check(f.app->diff->note_count == 3U && f.app->diff->notes[1].sent && !f.app->diff->notes[2].sent && diff_notes_unsent(f.app->diff) == 1U,
          "also when another head's page is open by then");
    close_page(&f);
}

static void test_seen_again(const char *document) {
    struct fixture f;
    bool ok = open_page(&f, document) && reload(f.app, NEXT("@@ -1 +1 @@\n-a\n+b\n"));
    if (ok) keys(f.app, " ");
    check(ok && diff_file_seen(f.app->diff, &f.app->diff->diff->files[0]), "a file is seen");
    ok = ok && reload(f.app, NEXT("@@ -8 +8 @@\n-a\n+b\n"));
    check(ok && diff_file_seen(f.app->diff, &f.app->diff->diff->files[0]), "it stays seen when it only moved");
    ok = ok && reload(f.app, NEXT("@@ -8 +8 @@\n-a\n+c\n"));
    check(ok && !diff_file_seen(f.app->diff, &f.app->diff->diff->files[0]), "and not when it changed");
    close_page(&f);
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    test_lines(); test_files(); test_empty_files(); test_quoted_names(); test_bounds(); test_marks(); test_locate();
    test_long_line(argv[1]); test_moving(argv[1]); test_notes(argv[1]); test_leaving(argv[1]); test_seen_again(argv[1]);
    return failures ? 1 : 0;
}
