#define _XOPEN_SOURCE 700
#include "fleet/claims/claims.h"
#include "fleet/state/locks.h"
#include "fleet/state/stage.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* resources/<head> of a project holds what the head has: ports, a line
 * "<name><TAB><port>" for each, compose-project and database. */
#define PORTS 65536
#define PORTS_LIMIT 1048576U
struct resources { char project[64], directory[F_PATH], lock[96], own[F_PATH]; };
static bool resources_of(const struct subject *subject, struct resources *all) {
    char directory[F_PATH];
    return (f_project_directory(directory, all->project) && !f_path(all->directory, F_PATH, directory, "resources") &&
        !f_format(all->lock, sizeof(all->lock), "resources_%s", all->project) && !f_path(all->own, F_PATH, all->directory, subject->head.id)) || f_say_failed(&subject->by);
}
static bool lock(const struct subject *subject, const struct resources *all, const char *operation) {
    return f_lock(all->lock, operation) || f_say_no(&subject->by, "busy", "try again in a moment", "the resources of this project are in use");
}
/* The ports of a record: name ends at the tab, port at the newline. */
struct port { const char *name; size_t name_length; const char *port; size_t port_length; };
static bool next_port(const char **at, struct port *port) {
    while (**at) {
        size_t length = strcspn(*at, "\n"); const char *line = *at, *tab = memchr(line, '\t', length);
        *at += length + ((*at)[length] == '\n');
        if (!tab || tab == line) continue;
        *port = (struct port){line, (size_t)(tab - line), tab + 1, length - (size_t)(tab - line) - 1};
        return true;
    }
    return false;
}
static char *ports_of(const char *record) {
    char path[F_PATH], *ports = f_path(path, sizeof(path), record, "ports") ? NULL : f_read(path, PORTS_LIMIT);
    return ports ? ports : calloc(1, 1);
}

/* --- allocate --- */

struct wish { char **ports; size_t count; const char *compose, *database; };
static bool wish_read(const struct f_caller *by, struct wish *wish, int argc, char **argv) {
    for (int at = 0; at < argc; at += 2) {
        bool port = !strcmp(argv[at], "--port"), compose = !strcmp(argv[at], "--compose-project");
        if (!port && !compose && strcmp(argv[at], "--database")) return f_say_no(by, "invalid_input", "use --port, --compose-project, or --database", "unknown option '%s'", argv[at]);
        if (at + 1 == argc || !*argv[at + 1]) return f_say_no(by, "invalid_input", "run hydra resource --help", "%s requires a value", argv[at]);
        if (port) wish->ports[wish->count++] = argv[at + 1];
        else if (!plain_name(argv[at + 1])) return f_say_no(by, "invalid_input", "use letters, digits, ., _ and -", "invalid name '%s'", argv[at + 1]);
        else if (compose) wish->compose = argv[at + 1];
        else wish->database = argv[at + 1];
    }
    return argc || f_say_no(by, "invalid_input", "pass --port, --compose-project, or --database", "at least one resource is required");
}
struct taken { bool port[PORTS], compose, database; };
static void take_ports(struct taken *taken, const char *record) {
    char *ports = ports_of(record); const char *at = ports; struct port port;
    while (ports && next_port(&at, &port)) { long number = strtol(port.port, NULL, 10); if (number > 0 && number < PORTS) taken->port[number] = true; }
    free(ports);
}
static bool look_at_others(const struct resources *all, const struct wish *wish, struct taken *taken) {
    struct f_names heads; char record[F_PATH]; bool good = f_names_load(&heads, all->directory, "head_");
    for (size_t i = 0; good && i < heads.count; i++) {
        if (f_path(record, sizeof(record), all->directory, heads.names[i])) { good = false; break; }
        take_ports(taken, record);
        if (wish->compose && f_record_is(record, "compose-project", wish->compose)) taken->compose = true;
        if (wish->database && f_record_is(record, "database", wish->database)) taken->database = true;
    }
    f_names_free(&heads);
    return good;
}
static long port_number(const char *text, size_t length) {
    return length && length < 6 && strspn(text, "0123456789") >= length ? strtol(text, NULL, 10) : 0;
}
/* NAME=START-END, or NAME=PORT. */
static bool add_port(const struct f_caller *by, const char *wanted, struct taken *taken, struct hydra_text *ports) {
    size_t name = strcspn(wanted, "="); const char *range = wanted + name + (wanted[name] == '='), *end = strrchr(range, '-'); char called[128];
    long first = port_number(range, end ? (size_t)(end - range) : strlen(range)), last = end ? port_number(end + 1, strlen(end + 1)) : first;
    if (!wanted[name] || f_format(called, sizeof(called), "%.*s", (int)name, wanted) || !plain_name(called) || first < 1 || last >= PORTS || first > last)
        return f_say_no(by, "invalid_input", "example: --port http=3000-3999", "port must be NAME=START-END, not '%s'", wanted);
    while (first <= last && taken->port[first]) first++;
    if (first > last) return f_say_no(by, "conflict", "release a head's resources or choose another range", "every port of '%s' is taken", wanted);
    taken->port[first] = true;
    hydra_text_format(ports, "%s\t%ld\n", called, first);
    return true;
}
static bool save(const struct subject *subject, const struct resources *all, const struct wish *wish, const char *ports) {
    struct f_stage stage = f_stage_open(all->directory, "resource");
    f_stage_put_text(&stage, "ports", ports, ""); f_stage_put(&stage, "head-id", subject->head.id); f_stage_put(&stage, "compose-project", wish->compose ? wish->compose : "");
    f_stage_put(&stage, "database", wish->database ? wish->database : ""); f_stage_put_time(&stage, "created-at", time(NULL));
    return f_stage_publish(&stage, all->own);
}
static bool allocate_locked(const struct subject *subject, const struct resources *all, const struct wish *wish) {
    static struct taken taken; const struct f_caller *by = &subject->by; struct hydra_text text = {0}; char *ports; bool good;
    if (f_mkdirs(all->directory) || !look_at_others(all, wish, &taken)) return f_say_failed(by);
    if (f_record_directory(all->directory, subject->head.id)) return f_say_no(by, "conflict", "run hydra resource release <head> first", "'%s' has resources already", subject->branch);
    if (taken.compose || taken.database) return f_say_no(by, "conflict", "choose a distinct name", "another head uses '%s'", taken.compose ? wish->compose : wish->database);
    for (size_t i = 0; i < wish->count; i++) if (!add_port(by, wish->ports[i], &taken, &text)) { hydra_text_free(&text); return false; }
    ports = hydra_text_take(&text);
    good = ports && save(subject, all, wish, ports);
    free(ports);
    return good || f_say_failed(by);
}
static int allocate(struct subject *subject, int argc, char **argv) {
    struct wish wish = {.ports = calloc((size_t)argc, sizeof(char *))}; struct resources all; bool done = false;
    if (wish.ports && wish_read(&subject->by, &wish, argc - 2, argv + 2) && subject_load(subject, argv[1]) && resources_of(subject, &all) && lock(subject, &all, "parallel resource allocate")) {
        done = allocate_locked(subject, &all, &wish);
        f_unlock(all.lock);
    }
    free(wish.ports);
    if (done) printf("Resources allocated for %s\n", subject->branch);
    return done ? 0 : 1;
}

/* --- release, env and status --- */

static int release(struct subject *subject, const struct resources *all) {
    bool gone;
    if (!lock(subject, all, "parallel resource release")) return 1;
    gone = f_present(all->own) == F_MISSING || !f_remove_tree(all->own);
    f_unlock(all->lock);
    if (!gone) return f_say_failed(&subject->by) ? 0 : 1;
    printf("Resources released for %s\n", subject->branch);
    return 0;
}
static void say_variables(const char *ports, const char *compose, const char *database) {
    struct port port;
    while (next_port(&ports, &port)) {
        fputs("HYDRA_PORT_", stdout);
        for (size_t i = 0; i < port.name_length; i++) putchar(strchr(".-", port.name[i]) ? '_' : toupper((unsigned char)port.name[i]));
        printf("=%.*s\n", (int)port.port_length, port.port);
    }
    if (*compose) printf("COMPOSE_PROJECT_NAME=%s\n", compose);
    if (*database) printf("HYDRA_DATABASE=%s\n", database);
}
static void say_resources(const struct subject *subject, const char *ports, const char *compose, const char *database) {
    struct port port; char name[128], number[16];
    if (!subject->by.json) {
        while (next_port(&ports, &port)) printf("port\t%.*s\t%.*s\n", (int)port.name_length, port.name, (int)port.port_length, port.port);
        printf("compose-project\tvalue\t%s\ndatabase\tvalue\t%s\n", compose, database);
        return;
    }
    fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"resource status\",\"data\":{\"branch\":", stdout); f_print_json(subject->branch); fputs(",\"resources\":[", stdout);
    while (next_port(&ports, &port)) {
        if (f_format(name, sizeof(name), "%.*s", (int)port.name_length, port.name) || f_format(number, sizeof(number), "%.*s", (int)port.port_length, port.port)) continue;
        fputs("{\"kind\":\"port\",\"name\":", stdout); f_print_json(name); fputs(",\"value\":", stdout); f_print_json(number); fputs("},", stdout);
    }
    fputs("{\"kind\":\"compose-project\",\"name\":\"value\",\"value\":", stdout); f_print_json(compose);
    fputs("},{\"kind\":\"database\",\"name\":\"value\",\"value\":", stdout); f_print_json(database); puts("}]}}");
}
static int say(const struct subject *subject, const struct resources *all, bool variables) {
    char *ports, *compose, *database;
    if (!f_record_directory(all->directory, subject->head.id)) return f_say_no(&subject->by, "not_found", "allocate resources before inspecting them", "no resources recorded for %s", subject->branch) ? 0 : 1;
    ports = ports_of(all->own); compose = f_record_text(all->own, "compose-project"); database = f_record_text(all->own, "database");
    if (ports && compose && database) { if (variables) say_variables(ports, compose, database); else say_resources(subject, ports, compose, database); }
    free(ports); free(compose); free(database);
    return 0;
}
int resource_command(int argc, char **argv) {
    struct subject subject = {.by = {.command = "resource", .json = f_json_requested(argc, argv)}}; struct resources all; bool status, variables, gives;
    if (!subject_words(&subject, argc, argv, "run hydra resource allocate|status|env|release <head>")) return 1;
    if (!strcmp(argv[0], "allocate")) return allocate(&subject, argc, argv);
    status = !strcmp(argv[0], "status"); variables = !strcmp(argv[0], "env"); gives = !strcmp(argv[0], "release");
    if (!status && !variables && !gives) return f_say_no(&subject.by, "invalid_input", "use allocate, status, env, or release", "unknown action '%s'", argv[0]) ? 0 : 1;
    if (status) { f_caller_json(&subject.by, &argc, argv); subject.by.command = "resource status"; }
    if (variables) subject.by.command = "resource env";
    if (argc != 2) return f_refuse_argument(subject.by.json, "resource", argv[2], "run hydra resource --help");
    if (!subject_load(&subject, argv[1]) || !resources_of(&subject, &all)) return 1;
    return gives ? release(&subject, &all) : say(&subject, &all, variables);
}
