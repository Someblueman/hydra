#include "fleet/state/records.h"
#include "fleet/state/heads.h"
#include "fleet/support/files.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <json-c/json.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define VALUE_LIMIT (2U * 1024U * 1024U)

char *f_record_text(const char *directory, const char *name) {
    char *value = f_read_line(directory, name, VALUE_LIMIT);
    return value ? value : calloc(1, 1);
}
void f_record_copy(const char *directory, const char *name, char *out, size_t size) {
    char *value = f_read_line(directory, name, VALUE_LIMIT);
    if (!value || f_copy(out, size, value)) *out = '\0';
    free(value);
}
int64_t f_record_number(const char *directory, const char *name) {
    char text[32];
    f_record_copy(directory, name, text, sizeof(text));
    return *text && strlen(text) < 19 && strspn(text, "0123456789") == strlen(text) ? strtoll(text, NULL, 10) : 0;
}
bool f_record_is(const char *directory, const char *name, const char *value) {
    char *known = f_read_line(directory, name, VALUE_LIMIT); bool same = known && !strcmp(known, value);
    free(known);
    return same;
}
bool f_record_has(const char *directory, const char *name) {
    char path[F_PATH];
    return !f_path(path, sizeof(path), directory, name) && f_present(path) == F_FOUND;
}
bool f_record_put(const char *directory, const char *name, const char *value) {
    char path[F_PATH]; struct hydra_text text = {0}; char *line; bool done;
    if (strchr(value, '\n') || f_path(path, sizeof(path), directory, name)) return false;
    hydra_text_add(&text, value); hydra_text_add(&text, "\n");
    if (!(line = hydra_text_take(&text))) return false;
    done = !f_write(path, line, strlen(line), true);
    free(line);
    return done;
}
bool f_record_put_number(const char *directory, const char *name, int64_t value) {
    char text[32];
    return !f_format(text, sizeof(text), "%" PRId64, value) && f_record_put(directory, name, text);
}
bool f_record_make(const char *directory, const char *name) {
    char path[F_PATH];
    return !f_path(path, sizeof(path), directory, name) && !f_mkdirs(path);
}

bool f_record_digest(const char *directory, const char *name, char digest[72]) {
    char path[F_PATH], *argv[] = {(char *)"git", (char *)"hash-object", (char *)"--no-filters", (char *)"--", path, NULL}, *line;
    bool done;
    if (f_path(path, sizeof(path), directory, name)) return false;
    line = f_answer_line(argv);
    done = line && *line && !f_copy(digest, 72, line);
    free(line);
    return done;
}

void f_add_json(struct hydra_text *text, const char *value) {
    json_object *string = json_object_new_string(value);
    if (string) hydra_text_add(text, json_object_to_json_string_ext(string, JSON_C_TO_STRING_PLAIN | JSON_C_TO_STRING_NOSLASHESCAPE));
    else text->failed = true;
    json_object_put(string);
}
/* The number of the next line, or -1. A last line without its newline counts
 * as one and *open is set. */
static int64_t next_line(int fd, bool *open) {
    char block[16384], last = '\n'; int64_t lines = 0; ssize_t got;
    while ((got = read(fd, block, sizeof(block))) != 0) {
        if (got < 0) { if (errno == EINTR) continue; return -1; }
        for (ssize_t i = 0; i < got; i++) lines += block[i] == '\n';
        last = block[got - 1];
    }
    *open = last != '\n';
    return lines + (*open ? 2 : 1);
}
static char *log_line(int64_t number, const char *subject, const char *type, const char *detail, bool after_open) {
    struct hydra_text text = {0}; char when[32]; time_t now = time(NULL); struct tm utc;
    if (!gmtime_r(&now, &utc) || !strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%SZ", &utc)) return NULL;
    hydra_text_format(&text, "%s{\"schema_version\":1,\"sequence\":%" PRId64 ",\"occurred_at\":\"%s\",%s,\"type\":", after_open ? "\n" : "", number, when, subject);
    f_add_json(&text, type); hydra_text_add(&text, ",\"detail\":"); f_add_json(&text, detail); hydra_text_add(&text, "}\n");
    return hydra_text_take(&text);
}
bool f_record_log(const char *directory, const char *subject, const char *type, const char *detail) {
    char path[F_PATH], *line = NULL; int fd; int64_t number; bool open_line = false, done;
    if (f_path(path, sizeof(path), directory, "events.jsonl")) return false;
    if ((fd = open(path, O_RDWR | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600)) < 0) return false;
    if ((number = next_line(fd, &open_line)) > 0) line = log_line(number, subject, type, detail, open_line);
    done = line && !f_append(fd, line, strlen(line), false);
    free(line);
    return !close(fd) && done;
}
