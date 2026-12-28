#include "fleet/away/away.h"
#include "fleet/placement/placement.h"
#include "fleet/plan/plan.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/parallel.h"
#include "fleet/support/process.h"
#include "fleet/task/task.h"
#include "fleet/transport/remote.h"
#include <dirent.h>
#include <stdlib.h>
#include <string.h>

/* What the registered hosts can do for this project, and the choice of one
 * for a plan. Every host is asked each time: nothing here is remembered. */

#define HOST_SECONDS 25U

json_object *away_request(const char *host, const char *op, json_object *args, unsigned seconds) {
    struct f_remote remote;
    json_object *request, *reply;
    if (f_remote_load(host, &remote)) return f_error("fleet-away", "unknown_host", "no computer of that name is registered; see hydra remote list");
    request = json_object_new_object();
    f_int_add(request, "protocol", F_PROTOCOL); f_string_add(request, "action", "away");
    f_string_add(args, "op", op); json_object_object_add(request, "args", json_object_get(args));
    /* Only facts reads alone, so only facts may go out with the handshake. */
    reply = strcmp(op, "facts") ? f_request(&remote, request, seconds) : f_request_if_capable(&remote, AWAY_CAPABILITY, request, 10, seconds);
    json_object_put(request);
    return reply;
}
json_object *away_roots(const char *source) {
    char *argv[] = {"rev-list", "--max-parents=0", "HEAD", NULL};
    struct f_capture cap = {0};
    json_object *roots = json_object_new_array();
    if (!task_git(source, argv, &cap))
        for (char *line = cap.out, *next; line && *line && away_length(roots) < 16; line = next) {
            if ((next = strchr(line, '\n'))) *next++ = '\0';
            json_object_array_add(roots, json_object_new_string(line));
        }
    f_capture_free(&cap);
    return roots;
}

static const char *lacks(json_object *missing, char *text, size_t size) {
    size_t used = (size_t)snprintf(text, size, "lacks");
    for (size_t i = 0; i < away_length(missing) && used < size; i++) {
        const char *tool = f_text(json_object_array_get_idx(missing, i));
        bool agent = !strncmp(tool, "profile:", 8);
        used += (size_t)snprintf(text + used, size - used, "%s %s%s", i ? "," : "", agent ? "the agent " : "", agent ? tool + 8 : tool);
    }
    return text;
}
/* Why the host cannot take the plan, or NULL. */
static const char *problem_of(json_object *reply, const char *host, char *text, size_t size) {
    json_object *data = f_field(reply, "data"), *missing = f_field(data, "missing"), *load = f_field(data, "load");
    if (!reply) return "cannot be reached, or its Hydra is too old for this: see hydra fleet doctor";
    if (!json_object_get_boolean(f_field(reply, "ok"))) return f_string(f_field(reply, "error"), "message");
    if (!f_string(data, "project")) {
        (void)f_format(text, size, "does not have this project: hydra remote project %s, then hydra fleet init there", host);
        return text;
    }
    if (placement_drained(host)) return "takes no new work: hydra fleet placement undrain";
    if (json_object_get_int64(f_field(load, "disk_free_kb")) < json_object_get_int64(f_field(load, "disk_floor_kb"))) return "has too little free disk space";
    return away_length(missing) ? lacks(missing, text, size) : NULL;
}
static json_object *host_row(const char *host, json_object *roots, json_object *tools) {
    json_object *args = json_object_new_object(), *row = json_object_new_object(), *reply;
    const char *problem;
    char text[1024];
    json_object_object_add(args, "roots", json_object_get(roots));
    if (tools) json_object_object_add(args, "tools", json_object_get(tools));
    reply = away_request(host, "facts", args, HOST_SECONDS);
    problem = problem_of(reply, host, text, sizeof(text));
    f_string_add(row, "host", host);
    json_object_object_add(row, "usable", json_object_new_boolean(!problem)); f_nullable_add(row, "problem", problem);
    if (json_object_get_boolean(f_field(reply, "ok"))) {
        const char *const keys[] = {"project", "platform", "agents", "load", NULL};
        for (size_t i = 0; keys[i]; i++) f_copy_field(row, keys[i], f_field(reply, "data"), keys[i]);
    }
    json_object_put(args); json_object_put(reply);
    return row;
}
static bool free_now(json_object *row) {
    json_object *load = f_field(row, "load");
    return json_object_get_boolean(f_field(row, "usable")) && json_object_get_int64(f_field(load, "busy")) < json_object_get_int64(f_field(load, "capacity"));
}
static int by_name(const void *a, const void *b) {
    return strcmp(f_text(*(json_object *const *)a), f_text(*(json_object *const *)b));
}
struct asking { json_object *names, *roots, *tools; };
static json_object *ask_host(void *context, size_t host) {
    const struct asking *asking = context;
    return host_row(f_text(json_object_array_get_idx(asking->names, host)), asking->roots, asking->tools);
}
static json_object *unanswered(const char *host) {
    json_object *row = json_object_new_object();
    f_string_add(row, "host", host); json_object_object_add(row, "usable", json_object_new_boolean(false));
    f_string_add(row, "problem", f_stopped ? "was not asked: interrupted" : "could not be asked: this computer could not start the request");
    return row;
}
/* Every registered host, or only the one named. All are asked at once. */
static json_object *host_rows(const char *source, const char *only, json_object *tools) {
    struct asking asking = {.names = only ? json_object_new_array() : f_remotes(), .roots = away_roots(source), .tools = tools};
    json_object *rows;
    if (only) json_object_array_add(asking.names, json_object_new_string(only));
    json_object_array_sort(asking.names, by_name);
    rows = f_parallel(away_length(asking.names), F_PARALLEL, F_LIMIT, ask_host, &asking);
    for (size_t i = 0; i < away_length(rows); i++) if (!json_object_array_get_idx(rows, i))
        json_object_array_put_idx(rows, i, unanswered(f_text(json_object_array_get_idx(asking.names, i))));
    json_object_put(asking.roots); json_object_put(asking.names);
    return rows;
}

static void print_host(json_object *row) {
    json_object *load = f_field(row, "load"), *agents = f_field(row, "agents"), *platform = f_field(row, "platform");
    const char *problem = f_string(row, "problem"), *state = free_now(row) ? "free" : "busy";
    printf("%s\n", f_string(row, "host"));
    if (problem) printf("  Cannot be used: %s\n", problem);
    else printf("  Now: %s (%d of %d places taken)\n", state, json_object_get_int(f_field(load, "busy")), json_object_get_int(f_field(load, "capacity")));
    if (platform) printf("  Computer: %s %s, %d processors\n", f_string(platform, "os"), f_string(platform, "arch"), json_object_get_int(f_field(load, "processors")));
    if (!agents) return;
    printf("  Agents: ");
    for (size_t i = 0; i < away_length(agents); i++) printf("%s%s", i ? ", " : "", f_text(json_object_array_get_idx(agents, i)));
    puts(away_length(agents) ? "" : "none found");
}
/* away-hosts <source> [--json] */
json_object *away_hosts_cli(int argc, char **argv) {
    json_object *rows, *data;
    if (argc < 2 || argc > 3 || (argc == 3 && strcmp(argv[2], "--json"))) return plan_failure("plan hosts", "invalid_arguments", "use plan hosts [--json]", "run hydra plan --help");
    rows = host_rows(argv[1], NULL, NULL);
    for (size_t i = 0; i < away_length(rows); i++) json_object_object_add(json_object_array_get_idx(rows, i), "free", json_object_new_boolean(free_now(json_object_array_get_idx(rows, i))));
    if (argc == 3) { data = json_object_new_object(); json_object_object_add(data, "hosts", rows); return f_success("plan hosts", data); }
    if (!away_length(rows)) puts("Plans run on this computer; no other one is set up. Add one with: hydra remote setup NAME USER@HOST");
    for (size_t i = 0; i < away_length(rows); i++) print_host(json_object_array_get_idx(rows, i));
    if (away_length(rows)) puts("\nA plan says where it runs with \"host\": one of these names, or \"any\" for whichever is free.");
    json_object_put(rows);
    return NULL;
}

/* Runs from here to the host that it does not know of yet. */
static int64_t on_the_way(const char *runs, const char *host) {
    char run[F_PATH], away[F_PATH];
    int64_t count = 0;
    struct dirent *entry;
    DIR *all = opendir(runs);
    while (all && (entry = readdir(all))) {
        char *name, *started, *state;
        if (strncmp(entry->d_name, "run_", 4) || f_path(run, sizeof(run), runs, entry->d_name) || f_path(away, sizeof(away), run, "away") || !(name = f_read_line(away, "host", 256))) continue;
        started = f_read_line(away, "started", 64); state = f_read_line(run, "state", 64);
        count += !strcmp(name, host) && !started && state && (!strcmp(state, "running") || !strcmp(state, "pending"));
        free(name); free(started); free(state);
    }
    if (all) closedir(all);
    return count;
}
static void add_on_the_way(json_object *rows, const char *runs) {
    for (size_t i = 0; i < away_length(rows); i++) {
        json_object *row = json_object_array_get_idx(rows, i), *load = f_field(row, "load");
        if (load) f_int_add(load, "busy", json_object_get_int64(f_field(load, "busy")) + on_the_way(runs, f_string(row, "host")));
    }
}
static double share_taken(json_object *row) {
    json_object *load = f_field(row, "load");
    return (double)json_object_get_int64(f_field(load, "busy")) / (double)json_object_get_int64(f_field(load, "capacity"));
}
static json_object *best(json_object *rows) {
    json_object *chosen = NULL;
    for (size_t i = 0; i < away_length(rows); i++) {
        json_object *row = json_object_array_get_idx(rows, i);
        if (free_now(row) && (!chosen || share_taken(row) < share_taken(chosen))) chosen = row;
    }
    return chosen;
}
static void why_none(json_object *rows, struct hydra_text *out) {
    hydra_text_add(out, "local\t");
    if (!away_length(rows)) hydra_text_add(out, "no other computer is set up");
    for (size_t i = 0; i < away_length(rows); i++) {
        json_object *row = json_object_array_get_idx(rows, i);
        const char *problem = f_string(row, "problem");
        hydra_text_format(out, "%s%s %.200s", i ? "; " : "", f_string(row, "host"), problem ? problem : "is busy");
    }
}
/* Hosts that are not to be chosen, whatever they could take. */
static void leave_out(json_object *rows, char **hosts, int count) {
    for (size_t i = 0; i < away_length(rows); i++) {
        json_object *row = json_object_array_get_idx(rows, i);
        for (int k = 0; k < count; k++) {
            if (strcmp(hosts[k], f_string(row, "host"))) continue;
            json_object_object_add(row, "usable", json_object_new_boolean(false)); f_nullable_add(row, "problem", "has as many parts of this epic as you allow");
        }
    }
}
/* The free computer that takes a plan for any, or why there is none. */
static void place_any(json_object *rows, const char *runs, char **out, int count, struct hydra_text *place) {
    json_object *chosen;
    add_on_the_way(rows, runs);
    leave_out(rows, out, count);
    if ((chosen = best(rows))) hydra_text_add(place, f_string(chosen, "host")); else why_none(rows, place);
}
static json_object *unusable(const char *host, json_object *row) {
    char message[1400];
    (void)f_format(message, sizeof(message), "%s %s", host, f_string(row, "problem"));
    return plan_failure("workflow plan", "host_unusable", message, "see hydra plan hosts; or let the agent publish the plan with another host");
}
json_object *away_choose(const struct away_wish *wish, char **place) {
    json_object *plan = f_field(wish->compiled, "plan"), *rows, *result = NULL; struct hydra_text text = {0};
    const char *bound = away_bound(plan);
    bool any = !strcmp(wish->host, AWAY_ANY);
    *place = NULL;
    if (bound && !any) return plan_failure("workflow plan", "not_movable", bound, "leave host out of the plan");
    if (bound) hydra_text_format(&text, "local\t%s", bound);
    else {
        rows = host_rows(wish->source, any ? NULL : wish->host, f_field(f_field(plan, "envelope"), "tools"));
        if (any) place_any(rows, wish->runs, wish->without, wish->count, &text);
        else if (json_object_get_boolean(f_field(json_object_array_get_idx(rows, 0), "usable"))) hydra_text_add(&text, wish->host);
        else result = unusable(wish->host, json_object_array_get_idx(rows, 0));
        json_object_put(rows);
    }
    *place = hydra_text_take(&text);
    return *place || result ? result : plan_failure("workflow plan", "out_of_memory", "no computer could be chosen", "try again");
}

/* away-place <compiled> <host> <source> <runs> [<host left out>...] */
json_object *away_place_cli(int argc, char **argv) {
    json_object *compiled = argc >= 5 ? plan_read(argv[1]) : NULL, *result; char *place;
    if (!compiled || !away_host_name(argv[2])) { json_object_put(compiled); return plan_failure("workflow plan", "invalid_arguments", "use away-place <compiled> <host> <source> <runs> [<host left out>...]", "run hydra plan --help"); }
    result = away_choose(&(struct away_wish){compiled, argv[2], argv[3], argv[4], argv + 5, argc - 5}, &place);
    if (!result) puts(place);
    free(place); json_object_put(compiled);
    return result;
}
