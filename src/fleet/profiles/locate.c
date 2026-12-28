#define _XOPEN_SOURCE 700
#include "fleet/profiles/profiles.h"
#include "fleet/agent/agent.h"
#include "fleet/head/start.h"
#include "fleet/setup/setup.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/parallel.h"
#include "fleet/workflow/workflow_drive.h"
#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* A program that is not on PATH, such as one in an installer's ~/.local/bin,
 * can be recorded by its absolute path. PATH always goes first, so a record
 * never hides an installed program. */

#define USAGE "use hydra agent locate [--json] [--record EXECUTABLE /absolute/path] [--forget EXECUTABLE]"
#define BY_NAME "use the executable's file name, such as claude or cursor-agent"

/* --- what is there --- */

/* source is "path", "record" or "search"; only a recordable program is run,
 * and only for its version. */
struct candidate { size_t agent; const char *source; char *path; bool recordable; char version[201]; };
struct places { char **names; size_t count, room; };
struct inventory { struct candidate *rows; size_t count, room; struct places directories; };

static bool add_place(struct places *places, const char *directory) {
    struct stat info;
    if (stat(directory, &info) || !S_ISDIR(info.st_mode)) return true;
    if (wdr_grow((void **)&places->names, &places->room, places->count, sizeof(*places->names)) || !(places->names[places->count] = strdup(directory))) return false;
    places->count++;
    return true;
}
/* before / each directory in there / after. */
static bool add_each(struct places *places, const char *before, const char *after) {
    struct f_names names; char directory[F_PATH]; bool good = f_names_load(&names, before, "");
    for (size_t i = 0; good && i < names.count; i++)
        if (!f_format(directory, sizeof(directory), "%s/%s/%s", before, names.names[i], after)) good = add_place(places, directory);
    f_names_free(&names);
    return good;
}
/* One of setup_agent_search_dirs, below home when it starts with "~". */
static bool find_place(struct places *places, const char *home, const char *directory) {
    const char *star = strstr(directory, "/*/"); char path[F_PATH]; const bool below = *directory == '~'; const int skip = below ? 1 : 0;
    if (below && *home != '/') return true;
    if (f_format(path, sizeof(path), "%s%.*s", below ? home : "", (int)(star ? star - directory : (ptrdiff_t)strlen(directory)) - skip, directory + skip)) return true;
    return star ? add_each(places, path, star + 3) : add_place(places, path);
}
static bool find_places(struct places *places) {
    const char *home = getenv("HOME"); bool good = true;
    for (size_t i = 0; good && setup_agent_search_dirs[i]; i++) good = find_place(places, home ? home : "", setup_agent_search_dirs[i]);
    return good;
}
static bool add(struct inventory *all, size_t agent, const char *source, const char *path) {
    struct candidate *row;
    if (!path || !agent_program(path)) return true;
    for (size_t i = 0; i < all->count; i++) if (all->rows[i].agent == agent && !strcmp(all->rows[i].path, path)) return true;
    if (wdr_grow((void **)&all->rows, &all->room, all->count, sizeof(*all->rows))) return false;
    row = &all->rows[all->count];
    *row = (struct candidate){.agent = agent, .source = source, .path = strdup(path), .recordable = !agent_location_wrong(setup_agent_executable(agent), path)};
    if (!row->path) return false;
    all->count++;
    return true;
}
static bool look_for(struct inventory *all, size_t agent) {
    const char *executable = setup_agent_executable(agent); char *found = agent_on_path(executable, false), *recorded = agent_location_recorded(executable), path[F_PATH];
    bool good = add(all, agent, "path", found) && add(all, agent, "record", recorded);
    for (size_t i = 0; good && i < all->directories.count; i++)
        good = f_path(path, sizeof(path), all->directories.names[i], executable) || add(all, agent, "search", path);
    free(found); free(recorded);
    return good;
}
static json_object *ask_version(void *context, size_t item) {
    const struct candidate *row = &((struct inventory *)context)->rows[item]; char version[201] = "";
    if (row->recordable) profile_version(row->path, version);
    return *version ? json_object_new_string(version) : NULL;
}
/* Some agents take a second to say it, so all are asked at once. */
static void ask_versions(struct inventory *all) {
    json_object *answers = f_parallel(all->count, F_PARALLEL, 4096, ask_version, all);
    for (size_t i = 0; answers && i < all->count; i++) {
        const char *version = f_text(json_object_array_get_idx(answers, i));
        if (version) (void)f_copy(all->rows[i].version, sizeof(all->rows[i].version), version);
    }
    json_object_put(answers);
}
static void inventory_free(struct inventory *all) {
    for (size_t i = 0; i < all->count; i++) free(all->rows[i].path);
    for (size_t i = 0; i < all->directories.count; i++) free(all->directories.names[i]);
    free(all->rows); free(all->directories.names);
}
static bool inventory_load(struct inventory *all, bool versions) {
    bool good;
    *all = (struct inventory){0};
    good = find_places(&all->directories);
    for (size_t i = 0; good && setup_agent_executable(i); i++) good = look_for(all, i);
    if (good && versions) ask_versions(all);
    return good;
}

/* --- showing it --- */

struct summary { const char *on_path, *recorded, *first, *status; size_t found; };
static const char *status_of(const struct summary *is) {
    if (is->on_path) return "on_path";
    if (is->recorded) return "recorded";
    if (!is->found) return "missing";
    return is->found == 1 ? "found_off_path" : "ambiguous";
}
static struct summary summarise(const struct inventory *all, size_t agent) {
    struct summary is = {0};
    for (size_t i = 0; i < all->count; i++) {
        const struct candidate *row = &all->rows[i];
        if (row->agent != agent) continue;
        if (!strcmp(row->source, "path")) is.on_path = row->path;
        else if (!strcmp(row->source, "record")) is.recorded = row->path;
        else if (!is.found++) is.first = row->path;
    }
    is.status = status_of(&is);
    return is;
}
static void print_candidates(const struct inventory *all, size_t agent) {
    const char *between = "";
    for (size_t i = 0; i < all->count; i++) {
        const struct candidate *row = &all->rows[i];
        if (row->agent != agent) continue;
        printf("%s{\"path\":", between); f_print_json(row->path); printf(",\"source\":\"%s\",\"version\":", row->source); f_print_json_or_null(row->version);
        printf(",\"recordable\":%s}", row->recordable ? "true" : "false");
        between = ",";
    }
}
static void print_json_row(const struct inventory *all, size_t agent) {
    const struct summary is = summarise(all, agent);
    printf("%s{\"profile\":\"%s\",\"executable\":\"%s\",\"on_path\":", agent ? "," : "", setup_agent_profile(agent), setup_agent_executable(agent));
    f_print_json_or_null(is.on_path ? is.on_path : ""); fputs(",\"candidates\":[", stdout); print_candidates(all, agent);
    fputs("],\"recorded\":", stdout); f_print_json_or_null(is.recorded ? is.recorded : ""); printf(",\"status\":\"%s\"}", is.status);
}
static void print_json(const struct inventory *all) {
    const char *home = getenv("HOME"), *path = getenv("PATH");
    fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"agent-locate\",\"data\":{\"schema\":\"agent-inventory\",\"schema_version\":1,\"home\":", stdout);
    f_print_json_or_null(home ? home : ""); fputs(",\"path\":", stdout); f_print_json_or_null(path ? path : ""); fputs(",\"search_dirs\":[", stdout);
    for (size_t i = 0; setup_agent_search_dirs[i]; i++) printf("%s\"%s\"", i ? "," : "", setup_agent_search_dirs[i]);
    fputs("],\"agents\":[", stdout);
    for (size_t i = 0; setup_agent_executable(i); i++) print_json_row(all, i);
    puts("]}}");
}
static void print_row(const struct inventory *all, size_t agent) {
    const struct summary is = summarise(all, agent); const char *executable = setup_agent_executable(agent);
    printf("%-10s %-14s %-15s ", setup_agent_profile(agent), executable, is.status);
    if (is.on_path || is.recorded) puts(is.on_path ? is.on_path : is.recorded);
    else if (is.found == 1) printf("%s (record: hydra agent locate --record %s %s)\n", is.first, executable, is.first);
    else if (is.found) printf("several candidates (first %s); record one explicitly\n", is.first);
    else puts("-");
}
static bool show(const struct f_caller *by) {
    struct inventory all; bool good = inventory_load(&all, by->json);
    if (!good) (void)f_say_failed(by);
    else if (by->json) print_json(&all);
    else {
        puts("PROFILE    EXECUTABLE     STATUS          LOCATION");
        for (size_t i = 0; setup_agent_executable(i); i++) print_row(&all, i);
    }
    inventory_free(&all);
    return good;
}

/* --- records --- */

static bool say_done(const struct f_caller *by, const char *executable, const char *path) {
    if (by->json) {
        printf("{\"schema_version\":1,\"ok\":true,\"command\":\"agent-locate\",\"data\":{\"executable\":\"%s\",\"recorded\":", executable);
        f_print_json_or_null(path ? path : ""); puts("}}");
    } else if (path) printf("Recorded %s at %s (used when %s is not on PATH)\n", executable, path, executable);
    else printf("Forgot any recorded location for %s\n", executable);
    return true;
}
/* A directory of the user's own that nobody else can read, and no link. */
static bool own_directory(const char *path) {
    struct stat info;
    if (mkdir(path, 0700) && errno != EEXIST) return false;
    return !lstat(path, &info) && S_ISDIR(info.st_mode) && !chmod(path, 0700);
}
static bool record(const struct f_caller *by, const char *executable, const char *path) {
    const char *wrong = agent_location_wrong(executable, path); char agents[F_PATH], directory[F_PATH]; struct hydra_text text = {0}; char *next; bool done;
    if (!wrong) {
        done = !f_path(agents, sizeof(agents), f_home, "agents") && !f_path(directory, sizeof(directory), agents, "locations") && own_directory(agents) && own_directory(directory) && f_record_put(directory, executable, path);
        return done ? say_done(by, executable, path) : f_say_no(by, "io_failed", "make HYDRA_HOME/agents and HYDRA_HOME/agents/locations directories of your own, and no links", "cannot write the record of %s", executable);
    }
    hydra_text_format(&text, "choose an absolute path ending in /%s that you or root own and that is not group- or world-writable (chmod go-w)", executable);
    next = hydra_text_take(&text);
    (void)f_say_no(by, "location_invalid", next ? next : BY_NAME, "cannot record %s for %s: %s", path, executable, wrong);
    free(next);
    return false;
}
static bool forget(const struct f_caller *by, const char *executable) {
    char path[F_PATH];
    if (f_format(path, sizeof(path), "%s/agents/locations/%s", f_home, executable) || (unlink(path) && errno != ENOENT && errno != ENOTDIR))
        return f_say_no(by, "io_failed", "inspect HYDRA_HOME/agents/locations", "cannot remove the record of %s", executable);
    return say_done(by, executable, NULL);
}
bool agent_locate(struct f_caller *by, int argc, char **argv) {
    const bool recording = argc == 3 && !strcmp(argv[0], "--record"), forgetting = argc == 2 && !strcmp(argv[0], "--forget");
    by->command = "agent-locate";
    if (!argc) return show(by);
    if (!recording && !forgetting) return f_say_no(by, "invalid_input", USAGE, "unknown or incomplete agent locate option");
    if (!agent_location_name(argv[1])) return f_say_no(by, "invalid_input", BY_NAME, "invalid executable name '%s'", argv[1]);
    return recording ? record(by, argv[1], argv[2]) : forget(by, argv[1]);
}
