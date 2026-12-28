#include "fleet/centre/centre.h"
#include "fleet/state/locks.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* $HYDRA_HOME/attention/seen.tsv: identity, revision and when it was seen, one
 * row for each identity, the latest last. It is the user's preference and no
 * state of a workflow. */
#define ROWS_MOST 512U
#define FILE_MOST (1024U * 1024U)
#define LOCK "attention-seen"

static bool digest(const char *text, size_t length) { return length == 64 && strspn(text, "0123456789abcdef") >= 64; }
struct seen { char *text; const char **rows; size_t count; };

/* The rows that say something, without the one of identity unless it is NULL,
 * and at most as many as are kept. False only without memory. */
static bool seen_load(struct seen *seen, const char *path, const char *identity) {
    size_t lines = 1; char *rest = NULL;
    *seen = (struct seen){.text = f_private_entry(path, false) ? f_read(path, FILE_MOST) : NULL};
    for (const char *at = seen->text; at && *at; at++) lines += *at == '\n';
    if (!(seen->rows = calloc(lines, sizeof(*seen->rows)))) return false;
    for (char *line = seen->text ? strtok_r(seen->text, "\n", &rest) : NULL; line; line = strtok_r(NULL, "\n", &rest)) {
        size_t length = strcspn(line, "\t"); const char *revision = line + length + (line[length] == '\t'), *when = strchr(revision, '\t');
        if (!digest(line, length) || !when || !digest(revision, (size_t)(when - revision)) || strchr(when + 1, '\t') || (identity && !strncmp(line, identity, 64))) continue;
        seen->rows[seen->count++] = line;
    }
    return true;
}
static void seen_free(struct seen *seen) { free(seen->text); free(seen->rows); }
static size_t first_of(const struct seen *seen, size_t most) { return seen->count > most ? seen->count - most : 0; }

static int list(const char *path) {
    struct seen seen; bool good = seen_load(&seen, path, NULL); size_t first = first_of(&seen, ROWS_MOST);
    puts("HYDRA_ATTENTION_SEEN\t1");
    for (size_t i = first; good && i < seen.count; i++) printf("SEEN\t%.129s\n", seen.rows[i]);
    printf("END\t%zu\n", seen.count - first);
    seen_free(&seen);
    return good ? 0 : 1;
}
/* revision is NULL for an item that is to be unseen. */
static bool update(const char *path, const char *identity, const char *revision) {
    struct seen seen; struct hydra_text text = {0}; char *rows = NULL; bool good;
    if (!f_lock(LOCK, "attention seen")) return false;
    good = seen_load(&seen, path, identity);
    for (size_t i = first_of(&seen, ROWS_MOST - (revision ? 1 : 0)); good && i < seen.count; i++) hydra_text_format(&text, "%s\n", seen.rows[i]);
    if (revision) hydra_text_format(&text, "%s\t%s\t%lld\n", identity, revision, (long long)time(NULL));
    if (good) good = (rows = hydra_text_take(&text)) && !f_write(path, rows, strlen(rows), true);
    f_unlock(LOCK);
    hydra_text_free(&text); free(rows); seen_free(&seen);
    return good;
}
static bool whole_digest(const char *text) { return digest(text, strlen(text)); }
int seen_command(int argc, char **argv) {
    char directory[F_PATH], path[F_PATH]; const char *action = argc ? argv[0] : ""; bool marks = argc == 3 && !strcmp(action, "mark"), clears = argc == 2 && !strcmp(action, "clear");
    if (!marks && !clears && !(argc == 1 && !strcmp(action, "list"))) {
        fputs("Usage: hydra workflow attention-seen list | mark IDENTITY REVISION | clear IDENTITY\n", stderr);
        return 2;
    }
    for (int i = 1; i < argc; i++) if (!whole_digest(argv[i])) return 2;
    if (f_path(directory, sizeof(directory), f_home, "attention") || f_path(path, sizeof(path), directory, "seen.tsv")) return 1;
    if (argc > 1 && (f_mkdirs(directory) || !update(path, argv[1], marks ? argv[2] : NULL))) return 1;
    return list(path);
}
