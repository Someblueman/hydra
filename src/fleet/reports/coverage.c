#include "fleet/reports/reports.h"
#include "fleet/events/events.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <dirent.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* The file: "HYDRA_ACTIVITY_COVERAGE 1 UNKNOWN-BEFORE", then a line "FIRST
 * LAST" for each interval somebody watched, with tabs between. */
#define COVERAGE_HEADER "HYDRA_ACTIVITY_COVERAGE\t1\t"
#define TIME_MAX 4294967294LL
struct interval { int64_t first, last; };
struct coverage { int64_t unknown_before; struct interval *intervals; size_t count; };

static bool take_interval(struct coverage *coverage, char *line) {
    char *tab = strchr(line, '\t'); struct interval one;
    if (!tab) return false;
    *tab = '\0';
    one = (struct interval){event_number(line, TIME_MAX), event_number(tab + 1, TIME_MAX)};
    if (one.first < 0 || one.last < one.first || (coverage->count && one.first < coverage->intervals[coverage->count - 1].last)) return false;
    coverage->intervals[coverage->count++] = one;
    return true;
}
/* False for a damaged file. There is room for one interval more. */
static bool coverage_parse(struct coverage *coverage, char *text) {
    size_t lines = 2; char *line = text, *end;
    for (const char *at = text; *at; at++) lines += *at == '\n';
    if (strncmp(text, COVERAGE_HEADER, strlen(COVERAGE_HEADER)) || !(coverage->intervals = calloc(lines, sizeof(*coverage->intervals)))) return false;
    end = line + strcspn(line, "\n"); if (*end) *end++ = '\0';
    if ((coverage->unknown_before = event_number(line + strlen(COVERAGE_HEADER), TIME_MAX)) < 0) return false;
    for (line = end; *line; line = end) {
        end = line + strcspn(line, "\n"); if (*end) *end++ = '\0';
        if (!take_interval(coverage, line)) return false;
    }
    return true;
}
/* The newest interval goes on while the observer keeps reporting; after a gap
 * a new one starts. */
static void coverage_extend(struct coverage *coverage, int64_t now) {
    struct interval *last = coverage->count ? &coverage->intervals[coverage->count - 1] : NULL;
    if (last && now >= last->last && now - last->last <= COVERAGE_STALE) last->last = now;
    else if (!last || now > last->last) coverage->intervals[coverage->count++] = (struct interval){now, now};
}
static bool coverage_save(const struct coverage *coverage, const char *path, size_t most) {
    size_t from = coverage->count > most ? coverage->count - most : 0; struct hydra_text text = {0}; char *made; bool done;
    hydra_text_format(&text, COVERAGE_HEADER "%" PRId64 "\n", from ? coverage->intervals[from - 1].last : coverage->unknown_before);
    for (size_t i = from; i < coverage->count; i++) hydra_text_format(&text, "%" PRId64 "\t%" PRId64 "\n", coverage->intervals[i].first, coverage->intervals[i].last);
    made = hydra_text_take(&text);
    done = made && !f_write(path, made, strlen(made), true);
    free(made);
    return done;
}

static bool set_aside(const char *directory) {
    DIR *dir = opendir(directory); struct dirent *entry; bool found = false;
    while (dir && !found && (entry = readdir(dir))) found = !strncmp(entry->d_name, "coverage.corrupt.", 17);
    if (dir) closedir(dir);
    return found;
}
/* A file that cannot be read is kept beside the new one, and the time before
 * now is unknown, never quiet. */
static bool start_again(struct coverage *coverage, const char *directory, const char *path, int64_t now) {
    char aside[F_PATH]; struct stat info;
    if (!lstat(path, &info) && (f_format(aside, sizeof(aside), "%s.corrupt.%" PRId64, path, now) || rename(path, aside))) return false;
    free(coverage->intervals);
    *coverage = (struct coverage){.unknown_before = set_aside(directory) ? now : 0, .intervals = calloc(1, sizeof(*coverage->intervals))};
    return coverage->intervals != NULL;
}
static bool beat(const char *directory, const char *path, int64_t now, size_t most) {
    struct coverage coverage = {0}; char *text = f_read(path, F_LIMIT); bool done;
    done = (text && coverage_parse(&coverage, text)) || start_again(&coverage, directory, path, now);
    if (done && coverage.intervals) { coverage_extend(&coverage, now); done = coverage_save(&coverage, path, most); }
    free(text); free(coverage.intervals);
    return done;
}
static bool is_link(const char *path) { struct stat info; return !lstat(path, &info) && S_ISLNK(info.st_mode); }
bool coverage_beat(const char *project, int64_t now, size_t most) {
    char records[F_PATH], directory[F_PATH], path[F_PATH], lock[96]; bool done;
    if (!f_valid_id(project, "project_") || now < 0 || now > TIME_MAX || f_format(records, sizeof(records), "%s/projects/%s", f_state_root(), project) ||
        f_present(records) != F_FOUND || f_path(directory, sizeof(directory), records, "activity") || f_path(path, sizeof(path), directory, "coverage")) return false;
    if (is_link(directory) || is_link(path)) { fputs("Error: activity coverage must not be a symbolic link\n", stderr); return false; }
    if (f_mkdirs(directory) || f_format(lock, sizeof(lock), "activity_%s", project) || !f_lock(lock, "activity coverage")) return false;
    done = beat(directory, path, now, most);
    f_unlock(lock);
    return done;
}
