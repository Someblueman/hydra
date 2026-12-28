#include "fleet/sessions/sessions.h"
#include "fleet/events/events.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* What the agents of sessions used. waiting/usage.c writes the files, one for
 * each session of an instance's agent: lines D HOUR IN CACHED OUT. */

#define DAYS 14
#define FILE_MOST (1024U * 1024U)
struct used { int64_t in, cached, out; bool any; };
struct instance_used { struct used all, days[DAYS]; };

static void add(struct used *used, const int64_t counts[3]) {
    used->in += counts[0]; used->cached += counts[1]; used->out += counts[2]; used->any = true;
}
/* The numbers of a line; false for another line and for more cached than read. */
static bool line_read(char *line, int64_t *hour, int64_t counts[3]) {
    int64_t numbers[4];
    if (strncmp(line, "D\t", 2)) return false;
    for (int i = 0; i < 4; i++) {
        char *at = line + strcspn(line, "\t"), *end;
        if (!*at) return false;
        at++; end = at + strcspn(at, "\t");
        if ((*end != '\0') != (i < 3) || end - at > 14 || end == at || strspn(at, "0123456789") != (size_t)(end - at)) return false;
        numbers[i] = strtoll(at, NULL, 10); line = at;
    }
    *hour = numbers[0]; memcpy(counts, numbers + 1, 3 * sizeof(*counts));
    return counts[1] <= counts[0];
}
static void file_add(struct instance_used *used, const char *path, int64_t now) {
    struct stat info; char *text = lstat(path, &info) || !S_ISREG(info.st_mode) ? NULL : f_read(path, FILE_MOST);
    for (char *line = text, *end; line && *line; line = end) {
        int64_t hour, counts[3], day;
        end = line + strcspn(line, "\n"); if (*end) *end++ = '\0';
        if (!line_read(line, &hour, counts)) continue;
        day = now > hour ? (now - hour) / 86400 : 0;
        add(&used->all, counts);
        if (day < DAYS) add(&used->days[day], counts);
    }
    free(text);
}
static void row(struct hydra_text *rows, const char *id, const char *day, const struct used *used) {
    if (used->any) hydra_text_format(rows, "K\t%s\t%s\t%" PRId64 "\t%" PRId64 "\t%" PRId64 "\n", id, day, used->in, used->cached, used->out);
}
static void instance_rows(struct hydra_text *rows, const struct f_names *names, const char *directory, const char *id, int64_t now) {
    struct instance_used used = {0}; size_t length = strlen(id);
    for (size_t i = 0; i < names->count; i++) {
        char path[F_PATH]; const char *name = names->names[i];
        if (!strncmp(name, id, length) && (!name[length] || name[length] == '.') && !f_path(path, sizeof(path), directory, name)) file_add(&used, path, now);
    }
    row(rows, id, "-", &used.all);
    for (int day = 0; day < DAYS; day++) {
        char number[12];
        if (!f_format(number, sizeof(number), "%d", day)) row(rows, id, number, &used.days[day]);
    }
}
void session_usage_rows(const char *project, const char *const *ids, size_t count, int64_t now, struct hydra_text *rows) {
    char directory[F_PATH]; struct f_names names;
    if (f_path(directory, sizeof(directory), project, "usage") || !session_real_directory(directory)) return;
    if (!f_names_load(&names, directory, "instance_")) rows->failed = true;
    for (size_t i = 0; i < count; i++) instance_rows(rows, &names, directory, ids[i], now);
    f_names_free(&names);
}
