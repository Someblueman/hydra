#define _XOPEN_SOURCE 700
#include "fleet/reports/reports.h"
#include "fleet/support/files.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
const char *f_home, *f_hydra;

#define PROJECT "project_0123456789abcdef"
#define HEADER "HYDRA_ACTIVITY_COVERAGE\t1\t"
static char directory[F_PATH], file[F_PATH];

static bool beat(int64_t now) { return coverage_beat(PROJECT, now, COVERAGE_INTERVALS); }
static bool holds(const char *wanted) {
    char *text = f_read(file, 4096); bool same = text && !strcmp(text, wanted);
    if (!same) fprintf(stderr, "coverage holds:\n%s", text ? text : "nothing\n");
    free(text);
    return same;
}
static void one_interval_while_it_reports(void) {
    struct stat info;
    assert(beat(1000) && beat(1010) && beat(1010 + COVERAGE_STALE));
    assert(holds(HEADER "0\n1000\t1055\n"));
    assert(!stat(file, &info) && (info.st_mode & 0777) == 0600);
}
static void a_gap_starts_another(void) {
    assert(beat(2000) && beat(1500));
    assert(holds(HEADER "0\n1000\t1055\n2000\t2000\n"));
}
static void dropped_time_is_unknown(void) {
    assert(coverage_beat(PROJECT, 3000, 2));
    assert(holds(HEADER "1055\n2000\t2000\n3000\t3000\n"));
}
static void damage_is_set_aside(void) {
    static const char damaged[] = HEADER "0\n5000\t4000\n"; char kept[F_PATH], *text;
    assert(!f_write(file, damaged, strlen(damaged), true) && beat(6000));
    assert(holds(HEADER "6000\n6000\t6000\n"));
    assert(!f_path(kept, sizeof(kept), directory, "coverage.corrupt.6000") && (text = f_read(kept, 4096)) && !strcmp(text, damaged));
    free(text);
}
static void a_link_is_refused(void) {
    char elsewhere[F_PATH]; struct stat info;
    assert(!f_path(elsewhere, sizeof(elsewhere), f_home, "elsewhere") && !unlink(file) && !symlink(elsewhere, file));
    assert(!beat(7000) && lstat(elsewhere, &info));
}
int main(void) {
    char home[] = "/tmp/hydra-coverage.XXXXXX";
    assert((f_home = mkdtemp(home)) && !setenv("HYDRA_STATE_V2_ROOT", home, 1));
    assert(!coverage_beat(PROJECT, 1000, COVERAGE_INTERVALS)); /* no such project */
    assert(!f_format(directory, sizeof(directory), "%s/projects/" PROJECT "/activity", home) && !f_mkdirs(directory) && !f_path(file, sizeof(file), directory, "coverage"));
    one_interval_while_it_reports();
    a_gap_starts_another();
    dropped_time_is_unknown();
    damage_is_set_aside();
    a_link_is_refused();
    assert(!f_remove_tree(home));
    puts("activity coverage: all checks passed");
    return 0;
}
