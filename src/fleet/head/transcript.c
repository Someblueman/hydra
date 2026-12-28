#define _XOPEN_SOURCE 700
#include "fleet/head/head.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define KEPT_BYTES 1048576U
#define KEPT_FILES 10U

static const char word[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_";
static bool of_word(char byte) { return byte && strchr(word, byte); }
/* Whether the name that ends before at (an "=") is that of a secret. */
static bool secret_name(const char *text, const char *at) {
    static const char *const ends[] = {"TOKEN", "SECRET", "PASSWORD", "KEY"}; size_t length = 0;
    while (at - length > text && of_word(at[-1 - (long)length])) length++;
    for (size_t i = 0; i < sizeof(ends) / sizeof(*ends); i++) {
        size_t end = strlen(ends[i]);
        if (length >= end && !strncmp(at - end, ends[i], end)) return true;
    }
    return false;
}
/* How many bytes at a place are a secret. */
static size_t secret_at(const char *text, const char *at) {
    size_t key;
    if (at > text && at[-1] == '=' && secret_name(text, at - 1)) return strcspn(at, " \n");
    key = strncmp(at, "sk-", 3) ? 0 : strspn(at + 3, "-abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_");
    return key ? key + 3 : 0;
}
char *transcript_redact(const char *text) {
    struct hydra_text out = {0}; const char *from = text;
    for (const char *at = text; *at;) {
        size_t secret = secret_at(text, at);
        if (!secret) { at++; continue; }
        hydra_text_format(&out, "%.*s[REDACTED]", (int)(at - from), from);
        from = at += secret;
    }
    hydra_text_add(&out, from);
    return hydra_text_take(&out);
}
/* What the terminal shows; "" when it is gone. NULL only without memory. */
static char *shown(const char *session) {
    char pane[F_PATH], *argv[] = {(char *)"tmux", (char *)"capture-pane", (char *)"-p", (char *)"-S", (char *)"-2000", (char *)"-t", pane, NULL}, *text = NULL; struct f_capture cap = {0};
    if (!f_format(pane, sizeof(pane), "=%s:0.0", session) && !f_run(argv, NULL, 0, 30, &cap)) { text = cap.out; cap.out = NULL; }
    f_capture_free(&cap);
    return text ? text : calloc(1, 1);
}

struct kept { char *name; time_t changed; };
static int newest_first(const void *left, const void *right) {
    const struct kept *a = left, *b = right;
    if (a->changed != b->changed) return a->changed < b->changed ? 1 : -1;
    return strcmp(a->name, b->name);
}
static void drop_old(const char *directory) {
    struct f_names names; struct kept *files; char path[F_PATH]; struct stat info;
    if (f_names_load(&names, directory, "instance_") && names.count > KEPT_FILES && (files = calloc(names.count, sizeof(*files)))) {
        for (size_t i = 0; i < names.count; i++) {
            files[i].name = names.names[i];
            if (!f_path(path, sizeof(path), directory, names.names[i]) && !stat(path, &info)) files[i].changed = info.st_mtime;
        }
        qsort(files, names.count, sizeof(*files), newest_first);
        for (size_t i = KEPT_FILES; i < names.count; i++) if (!f_path(path, sizeof(path), directory, files[i].name)) (void)unlink(path);
        free(files);
    }
    f_names_free(&names);
}
static bool save(const char *directory, const char *path, const char *text) {
    size_t length = strlen(text), over = length > KEPT_BYTES ? length - KEPT_BYTES : 0;
    if (f_mkdirs(directory) || f_write(path, text + over, length - over, true)) return false;
    drop_old(directory);
    return true;
}
bool transcript_keep(const struct f_head *head, const char *instance, const char *session, const char *policy) {
    char record[F_PATH], directory[F_PATH], path[F_PATH], *text, *kept; bool full = !strcmp(policy, "full"), done;
    if (!strcmp(policy, "none")) return true;
    if (f_format(record, sizeof(record), "%s/instances/%s", head->directory, instance)) return false;
    /* Without a terminal there is nothing to keep, and the record says so. */
    if (!session) return f_record_put(record, "transcript-policy", "none");
    if (f_path(directory, sizeof(directory), head->directory, "transcripts") || f_format(path, sizeof(path), "%s/%s.txt", directory, instance)) return false;
    text = shown(session); kept = text && !full ? transcript_redact(text) : text;
    done = kept && save(directory, path, kept) && f_record_put(record, "transcript-policy", policy) && f_record_put(record, "transcript-path", path);
    if (kept != text) free(kept);
    free(text);
    return done;
}
