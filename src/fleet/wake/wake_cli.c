#include "fleet/wake/wake.h"
#include "fleet/support/files.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

struct options {
    const char *every, *check, *github, *task, *profile, *per_day, *at_once, *trust;
    const char *id, *title, *url, *text, *from, *about;
    bool install, json, help;
};
struct call {
    struct options o;
    const char *words[34]; /* the wake, then event IDs */
    int count;
    char project[F_PATH];
    struct wake_error error;
};

static const char usage[] =
    "Usage: hydra wake add <name> --do <instructions> [source] [--every <N>m|<N>h|<N>d [--install]]\n"
    "                      [--profile <profile>] [--per-day <n>] [--at-once <n>] [--trust members|everyone]\n"
    "       hydra wake send <name> < events          one JSON object a line, see docs/wakes.md\n"
    "       hydra wake send <name> --id <id> [--title <t>] [--url <u>] [--text <t>] [--about <a>] [--from member]\n"
    "       hydra wake run <name>                    check now; this is what the timer does\n"
    "       hydra wake list\n"
    "       hydra wake status <name>\n"
    "       hydra wake allow|dismiss <name> <event-id>...\n"
    "       hydra wake remove <name>\n"
    "\n"
    "A wake starts an agent when something happens outside Hydra. Sources:\n"
    "  --github pull-requests|issues|all   new and updated pull requests, new issues (needs gh)\n"
    "  --check <command>                   a command that prints the current events\n"
    "  neither, with --every               no event: an agent starts at that interval\n"
    "  neither, without --every            only what hydra wake send brings\n"
    "What exists when you add the wake starts nothing. Each event starts one agent, in a head\n"
    "of its own; at most --at-once (3; 1 without a source) are open and --per-day (10) start.\n"
    "Events by people outside the project wait until you allow them, unless --trust everyone.\n"
    "--every needs a timer: --install sets it up, or see hydra schedule status wake-<name>.\n"
    "Every form accepts --json.\n";

static int refuse(struct call *c, const char *message) { return wake_fail(&c->error, "invalid_input", message, "run hydra wake --help"); }

/* --- arguments --- */
static const char **option_value(struct options *o, const char *name) {
    const struct { const char *name, **value; } all[] = {
        {"--every", &o->every}, {"--check", &o->check}, {"--github", &o->github}, {"--do", &o->task}, {"--profile", &o->profile},
        {"--per-day", &o->per_day}, {"--at-once", &o->at_once}, {"--trust", &o->trust}, {"--id", &o->id}, {"--title", &o->title},
        {"--url", &o->url}, {"--text", &o->text}, {"--from", &o->from}, {"--about", &o->about},
    };
    size_t i;
    for (i = 0; i < sizeof(all) / sizeof(all[0]); i++) if (!strcmp(name, all[i].name)) return all[i].value;
    return NULL;
}
static bool *option_flag(struct options *o, const char *name) {
    if (!strcmp(name, "--install")) return &o->install;
    if (!strcmp(name, "--json") || !strcmp(name, "-j")) return &o->json;
    return !strcmp(name, "--help") || !strcmp(name, "-h") ? &o->help : NULL;
}
static int parse(struct call *c, int argc, char **argv) {
    int i, result = 0;
    for (i = 0; i < argc; i++) {
        bool *flag = option_flag(&c->o, argv[i]);
        const char **value = option_value(&c->o, argv[i]);
        if (flag) *flag = true;
        else if (value && i + 1 < argc) *value = argv[++i];
        else if (value || argv[i][0] == '-') result = refuse(c, value ? "an option needs a value" : "unknown option");
        else if (c->count == (int)(sizeof(c->words) / sizeof(c->words[0]))) result = refuse(c, "too many arguments");
        else c->words[c->count++] = argv[i];
    }
    return result;
}
/* What only the user does. An agent that reads outside text must not be able
 * to let more of it in by itself. As with plans, no security boundary. */
static int by_user(struct call *c) {
    static const char *const marks[] = {"HYDRA_HEAD_ID", "HYDRA_INSTANCE_ID", "HYDRA_WORKFLOW_STEP"};
    const char *allowed = getenv("HYDRA_PLAN_ALLOW_AGENT");
    size_t i;
    for (i = 0; !(allowed && !strcmp(allowed, "1")) && i < sizeof(marks) / sizeof(marks[0]); i++) {
        const char *value = getenv(marks[i]);
        if (value && *value) return wake_fail(&c->error, "agent_environment", "only the user sets up wakes and lets events in, not an agent in a head", "run this from your own terminal");
    }
    return 0;
}
static int number(struct call *c, const char *text, long fallback, long most, long *value) {
    char *end;
    *value = fallback;
    if (!text) return 0;
    *value = strtol(text, &end, 10);
    return *text && !*end && *value >= 1 && *value <= most ? 0 : refuse(c, "--per-day is 1 to 100 and --at-once is 1 to 16");
}

/* --- add --- */
static const char *source_of(const struct options *o) {
    if (o->github) return "github";
    if (o->check) return "command";
    return o->every ? "time" : "sent";
}
static int add_refused(struct call *c) {
    const struct options *o = &c->o;
    if (c->count != 1 || !wake_name_ok(c->words[0])) return refuse(c, "add needs one name of 1 to 48 lowercase letters, digits and single hyphens that starts with a letter");
    if (!o->task || !o->task[strspn(o->task, " \t\n")]) return refuse(c, "--do says what the agent has to do, and is required");
    if (strlen(o->task) > WAKE_DO) return refuse(c, "--do is limited to 8192 bytes");
    if (o->github && o->check) return refuse(c, "choose one source, --github or --check");
    if (o->github && !wake_github_kind(o->github)) return refuse(c, "--github is pull-requests, issues or all");
    if (o->trust && strcmp(o->trust, "members") && strcmp(o->trust, "everyone")) return refuse(c, "--trust is members or everyone");
    if (o->install && !o->every) return refuse(c, "--install sets up the timer of --every");
    return 0;
}
static json_object *new_config(struct call *c) {
    const struct options *o = &c->o;
    const char *source = source_of(o);
    json_object *config;
    long day, open;
    if (number(c, o->per_day, 10, 100, &day) || number(c, o->at_once, strcmp(source, "time") ? 3 : 1, 16, &open)) return NULL;
    config = json_object_new_object();
    f_int_add(config, "schema_version", 1);
    f_string_add(config, "wake", c->words[0]);
    f_int_add(config, "created_at", (int64_t)time(NULL));
    f_string_add(config, "source", source);
    f_nullable_add(config, "argument", o->github ? o->github : o->check);
    f_string_add(config, "do", o->task);
    f_nullable_add(config, "profile", o->profile);
    f_nullable_add(config, "every", o->every);
    f_int_add(config, "per_day", day); f_int_add(config, "at_once", open);
    f_string_add(config, "trust", o->trust ? o->trust : "members");
    return config;
}
static int schedule_name(char *out, size_t size, const char *wake) { return f_format(out, size, "wake-%s", wake); }
static int add_schedule(struct call *c) {
    char name[WAKE_NAME + 8];
    char *argv[] = {NULL, (char *)"schedule", (char *)"add", name, (char *)"--every", (char *)c->o.every, (char *)"--wake", (char *)c->words[0],
        c->o.install ? (char *)"--install" : NULL, NULL};
    if (!c->o.every) return 0;
    return schedule_name(name, sizeof(name), c->words[0]) || wake_hydra(argv, NULL, &c->error) ? -1 : 0;
}
/* The first check also proves that the source works. */
static json_object *first_check(struct call *c, struct wake *wake) {
    json_object *heads = wake_lock(wake, &c->error) ? NULL : wake_heads(&c->error), *problems = json_object_new_array(), *events = NULL, *result = NULL;
    const char *source = f_string(wake->config, "source");
    if (heads) events = strcmp(source, "time") ? wake_check(wake, heads, problems, &c->error) : json_object_new_array();
    if (events && json_object_array_length(problems)) {
        (void)wake_fail(&c->error, "invalid_event", json_object_get_string(json_object_array_get_idx(problems, 0)), "see docs/wakes.md for the format");
    } else if (events) result = wake_take(wake, events, heads, true, &c->error);
    if (result && wake_status_save(wake, NULL)) { json_object_put(result); result = NULL; }
    json_object_put(events); json_object_put(problems); json_object_put(heads);
    return result;
}
static int remove_records(struct wake *wake) { return f_remove_tree(wake->directory); }
static int add_command(struct call *c, json_object **data) {
    struct wake wake = {.lock = -1};
    json_object *config;
    int result;
    if (add_refused(c)) return -1;
    config = new_config(c);
    if (!config) return -1;
    result = wake_create(c->project, c->words[0], config, &c->error);
    json_object_put(config);
    if (result) return -1;
    if (!wake_open(&wake, c->project, c->words[0], &c->error) && (*data = first_check(c, &wake)) && !add_schedule(c)) {
        json_object_object_add(*data, "config", json_object_get(wake.config));
        f_nullable_add(*data, "timer", c->o.every ? (c->o.install ? "installed" : "needed") : NULL);
    } else {
        (void)remove_records(&wake);
        result = -1;
    }
    wake_close(&wake);
    return result;
}

/* --- run and send --- */
static json_object *take(struct call *c, struct wake *wake, json_object *sent, json_object *problems) {
    json_object *heads = wake_lock(wake, &c->error) ? NULL : wake_heads(&c->error), *events = json_object_get(sent), *result = NULL;
    if (heads && !events) {
        events = wake_check(wake, heads, problems, &c->error);
        (void)wake_status_save(wake, events ? NULL : c->error.message);
    }
    if (events) result = heads ? wake_take(wake, events, heads, false, &c->error) : NULL;
    if (result) json_object_object_add(result, "problems", json_object_get(problems));
    json_object_put(events); json_object_put(heads);
    return result;
}
static json_object *sent_option(struct call *c) {
    const struct options *o = &c->o;
    json_object *input = json_object_new_object(), *event, *events = NULL;
    const char *reason;
    f_nullable_add(input, "id", o->id); f_nullable_add(input, "title", o->title); f_nullable_add(input, "url", o->url);
    f_nullable_add(input, "text", o->text); f_nullable_add(input, "from", o->from); f_nullable_add(input, "about", o->about);
    event = wake_event(input, &reason);
    if (event) { events = json_object_new_array(); json_object_array_add(events, event); }
    else (void)wake_fail(&c->error, "invalid_event", reason, "see docs/wakes.md for the format");
    json_object_put(input);
    return events;
}
static json_object *sent_input(struct call *c, json_object *problems) {
    char *text = malloc(F_LIMIT + 1U);
    json_object *events = NULL;
    size_t length = 0;
    if (!text || f_read_fd(STDIN_FILENO, text, F_LIMIT, &length)) (void)wake_fail(&c->error, "invalid_event", "the events could not be read, or are more than 8 MiB", NULL);
    else events = wake_parse(text, problems);
    free(text);
    return events;
}
static int one_name(struct call *c) { return c->count == 1 ? 0 : refuse(c, "name one wake"); }
static int run_command(struct call *c, json_object **data) {
    struct wake wake = {.lock = -1};
    json_object *problems = json_object_new_array();
    if (!one_name(c) && !wake_open(&wake, c->project, c->words[0], &c->error)) *data = take(c, &wake, NULL, problems);
    wake_close(&wake); json_object_put(problems);
    return *data ? 0 : -1;
}
static int send_command(struct call *c, json_object **data) {
    struct wake wake = {.lock = -1};
    json_object *problems = json_object_new_array(), *events = NULL;
    if (!one_name(c) && !wake_open(&wake, c->project, c->words[0], &c->error)) events = c->o.id ? sent_option(c) : sent_input(c, problems);
    if (events) *data = take(c, &wake, events, problems);
    /* The sender has to hear about a line that is no event. */
    if (*data && json_object_array_length(problems)) {
        (void)wake_fail(&c->error, "invalid_event", json_object_get_string(json_object_array_get_idx(problems, 0)), "the valid events were taken in; see docs/wakes.md for the format");
        json_object_put(*data); *data = NULL;
    }
    wake_close(&wake); json_object_put(events); json_object_put(problems);
    return *data ? 0 : -1;
}

/* --- allow and dismiss --- */
static json_object *find(json_object *records, const char *id) {
    size_t i, count = json_object_array_length(records);
    for (i = 0; i < count; i++) {
        json_object *record = json_object_array_get_idx(records, i);
        if (!strcmp(f_string(f_field(record, "event"), "id"), id)) return record;
    }
    return NULL;
}
static int decide_one(struct call *c, struct wake *wake, json_object *records, const char *id, const char *state) {
    json_object *record = find(records, id);
    const char *now = record ? f_string(record, "state") : NULL;
    if (!now) return wake_fail(&c->error, "event_not_found", "the wake has no event with that ID", "see hydra wake status");
    if (!strcmp(now, WAKE_STARTED)) return wake_fail(&c->error, "already_started", "that event already started an agent", "see hydra wake status");
    f_string_add(record, "state", state);
    f_nullable_add(record, "problem", NULL);
    return wake_event_save(wake, record) ? wake_fail(&c->error, "write_failed", "the event could not be saved", NULL) : 0;
}
static int names_events(struct call *c) { return c->count >= 2 ? 0 : refuse(c, "name a wake and the ID of at least one event"); }
static int decide(struct call *c, json_object **data, const char *state) {
    struct wake wake = {.lock = -1};
    json_object *records = NULL, *heads = NULL, *none = json_object_new_array();
    int i, result = -1;
    if (!names_events(c) && !wake_open(&wake, c->project, c->words[0], &c->error) && !wake_lock(&wake, &c->error))
        records = wake_events(&wake, &c->error);
    for (i = 1; records && i < c->count; i++) if ((result = decide_one(c, &wake, records, c->words[i], state))) break;
    if (records && !result) heads = wake_heads(&c->error);
    if (heads) *data = wake_take(&wake, none, heads, false, &c->error);
    wake_close(&wake); json_object_put(records); json_object_put(heads); json_object_put(none);
    return *data ? 0 : -1;
}
static int allow_command(struct call *c, json_object **data) { return decide(c, data, WAKE_READY); }
static int dismiss_command(struct call *c, json_object **data) { return decide(c, data, WAKE_DISMISSED); }

/* --- list, status and remove --- */
static json_object *describe(struct call *c, const char *name, bool events) {
    struct wake wake = {.lock = -1};
    json_object *result = NULL, *records = wake_open(&wake, c->project, name, &c->error) ? NULL : wake_events(&wake, &c->error);
    static const char *const states[] = {WAKE_WAITING, WAKE_READY, WAKE_STARTED, WAKE_FAILED};
    size_t i, j, count = records ? json_object_array_length(records) : 0;
    if (records) {
        result = json_object_new_object();
        f_string_add(result, "wake", name);
        json_object_object_add(result, "config", json_object_get(wake.config));
        json_object_object_add(result, "last_check", wake_status(&wake));
        for (j = 0; j < sizeof(states) / sizeof(states[0]); j++) {
            int64_t found = 0;
            for (i = 0; i < count; i++) found += !strcmp(f_string(json_object_array_get_idx(records, i), "state"), states[j]);
            f_int_add(result, states[j], found);
        }
        if (events) json_object_object_add(result, "events", json_object_get(records));
    }
    json_object_put(records); wake_close(&wake);
    return result;
}
static int status_command(struct call *c, json_object **data) {
    if (!one_name(c)) *data = describe(c, c->words[0], true);
    return *data ? 0 : -1;
}
/* One that cannot be read must not hide the others. */
static int list(struct call *c, json_object **data, bool events) {
    json_object *names = wake_names(c->project), *wakes = json_object_new_array();
    size_t i, count = json_object_array_length(names);
    for (i = 0; i < count; i++) {
        const char *name = json_object_get_string(json_object_array_get_idx(names, i));
        json_object *wake = describe(c, name, events);
        if (!wake) { wake = json_object_new_object(); f_string_add(wake, "wake", name); f_string_add(wake, "problem", c->error.message); }
        json_object_array_add(wakes, wake);
    }
    json_object_put(names);
    *data = json_object_new_object();
    json_object_object_add(*data, "wakes", wakes);
    return 0;
}
static int list_command(struct call *c, json_object **data) { return list(c, data, false); }
static int tui_command(struct call *c, json_object **data) { return list(c, data, true); }
static int remove_command(struct call *c, json_object **data) {
    struct wake wake = {.lock = -1};
    char name[WAKE_NAME + 8];
    char *argv[] = {NULL, (char *)"schedule", (char *)"remove", name, NULL};
    int result = one_name(c) ? -1 : wake_open(&wake, c->project, c->words[0], &c->error);
    /* A damaged record can still be removed. */
    if (result && c->error.code && !strcmp(c->error.code, "unreadable")) result = 0;
    if (!result) result = wake_lock(&wake, &c->error);
    if (!result && (!wake.config || f_string(wake.config, "every")) && !schedule_name(name, sizeof(name), c->words[0]))
        result = wake_hydra(argv, NULL, &c->error) && wake.config && !strstr(c->error.message, "does not exist") ? -1 : 0;
    if (!result && remove_records(&wake)) result = wake_fail(&c->error, "write_failed", "the records of the wake could not be removed", NULL);
    wake_close(&wake);
    if (result) return -1;
    *data = json_object_new_object();
    f_string_add(*data, "wake", c->words[0]);
    json_object_object_add(*data, "removed", json_object_new_boolean(true));
    return 0;
}

/* --- text --- */
static long amount(json_object *data, const char *key) { return (long)json_object_get_int64(f_field(data, key)); }
static void print_taken(json_object *data) {
    json_object *started = f_field(data, "started"), *problems = f_field(data, "problems");
    const char *name = f_string(data, "wake");
    size_t i, count = json_object_array_length(started);
    for (i = 0; i < count; i++) {
        json_object *record = json_object_array_get_idx(started, i);
        const char *branch = f_string(record, "branch"), *problem = f_string(record, "problem");
        printf("%s %s: %s\n", problem ? "Failed" : "Started", branch, problem ? problem : f_string(f_field(record, "event"), "title"));
    }
    if (!count && !amount(data, "ready")) printf("Nothing to start; %ld new event(s).\n", amount(data, "new"));
    if (amount(data, "waiting")) printf("%ld event(s) by people outside the project wait for you: hydra wake status %s\n", amount(data, "waiting"), name);
    if (amount(data, "ready")) printf("%ld event(s) wait for a free place (--at-once, --per-day); a later run starts them.\n", amount(data, "ready"));
    if (amount(data, "failed")) printf("%ld event(s) could not start an agent: hydra wake status %s\n", amount(data, "failed"), name);
    count = problems ? json_object_array_length(problems) : 0;
    for (i = 0; i < count; i++) printf("Left out: %s\n", json_object_get_string(json_object_array_get_idx(problems, i)));
}
static void print_added(json_object *data) {
    const char *name = f_string(data, "wake"), *timer = f_string(data, "timer"), *every = f_string(f_field(data, "config"), "every");
    printf("Added wake %s. %ld event(s) that exist already start nothing.\n", name, amount(data, "new"));
    if (!timer && !strcmp(f_string(f_field(data, "config"), "source"), "sent")) printf("Send it events with: hydra wake send %s\n", name);
    else if (!timer) printf("It has no timer (--every); check with: hydra wake run %s\n", name);
    else if (!strcmp(timer, "installed")) printf("Its timer is installed and runs every %s.\n", every);
    else printf("It needs a timer: hydra schedule install wake-%s\n", name);
}
static void print_time(int64_t when) {
    char text[32] = "never";
    time_t value = (time_t)when;
    struct tm local;
    if (when > 0 && localtime_r(&value, &local)) (void)strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
    fputs(text, stdout);
}
static void print_event(json_object *record) {
    json_object *event = f_field(record, "event");
    const char *state = f_string(record, "state"), *branch = f_string(record, "branch"), *problem = f_string(record, "problem");
    if (!strcmp(state, WAKE_KNOWN) || !strcmp(state, WAKE_REPLACED)) return;
    printf("  %-9s %s  %s\n", state, f_string(event, "id"), f_string(event, "title"));
    if (*f_string(event, "url")) printf("            %s\n", f_string(event, "url"));
    if (branch) printf("            head %s\n", branch);
    if (problem) printf("            %s\n", problem);
}
static void print_wake(json_object *wake) {
    json_object *config = f_field(wake, "config"), *last = f_field(wake, "last_check"), *events = f_field(wake, "events");
    const char *problem = f_string(wake, "problem"), *argument = f_string(config, "argument"), *every = f_string(config, "every");
    size_t i, count = events ? json_object_array_length(events) : 0;
    if (problem) { printf("%s: %s\n", f_string(wake, "wake"), problem); return; }
    printf("%s: %s%s%s%s%s, last check ", f_string(wake, "wake"), f_string(config, "source"), argument ? " " : "", argument ? argument : "",
        every ? ", every " : "", every ? every : "");
    print_time(json_object_get_int64(f_field(last, "checked_at")));
    printf("; %ld waiting, %ld ready, %ld started, %ld failed\n", amount(wake, WAKE_WAITING), amount(wake, WAKE_READY), amount(wake, WAKE_STARTED), amount(wake, WAKE_FAILED));
    if (f_string(last, "error")) printf("  The last check failed: %s\n", f_string(last, "error"));
    for (i = 0; i < count; i++) print_event(json_object_array_get_idx(events, i));
    if (events && amount(wake, WAKE_WAITING)) printf("Let an event start an agent with hydra wake allow %s <event-id>, or put it away with dismiss.\n", f_string(wake, "wake"));
}
static void print_list(json_object *data) {
    json_object *wakes = f_field(data, "wakes");
    size_t i, count = json_object_array_length(wakes);
    if (!count) puts("No wakes");
    for (i = 0; i < count; i++) print_wake(json_object_array_get_idx(wakes, i));
}
static void print_dismissed(json_object *data) {
    puts("Dismissed; no agent starts for it.");
    if (json_object_array_length(f_field(data, "started"))) print_taken(data);
}
/* What the control centre lists (src/tui/wakes.c), a row a line with tabs
 * between the fields: a wake whose check fails, and events that wait for the
 * user or could not start an agent, each followed by its text. */
#define ROW_TEXT (WAKE_TEXT + 1)
static void field(const char *text) {
    putchar('\t');
    for (; text && *text; text++) putchar((unsigned char)*text < 0x20 || *text == 0x7F ? ' ' : *text);
}
static void print_text_rows(const char *text) {
    char shown[ROW_TEXT], *line = shown;
    (void)hydra_text_show(shown, sizeof(shown), text);
    while (line && *line) {
        char *end = strchr(line, '\n');
        if (end) *end = '\0';
        putchar('T'); field(line); putchar('\n');
        line = end ? end + 1 : NULL;
    }
}
static void print_event_row(json_object *wake, json_object *record) {
    json_object *event = f_field(record, "event");
    const char *state = f_string(record, "state");
    if (strcmp(state, WAKE_WAITING) && strcmp(state, WAKE_FAILED)) return;
    putchar('V');
    field(f_string(wake, "wake")); field(f_string(event, "id")); field(state); field(f_string(event, "from"));
    printf("\t%lld", (long long)json_object_get_int64(f_field(record, "recorded_at")));
    field(f_string(event, "title")); field(f_string(event, "url")); field(f_string(record, "problem"));
    field(f_string(f_field(wake, "config"), "do"));
    putchar('\n');
    print_text_rows(f_string(event, "text"));
}
static void print_tui(json_object *data) {
    json_object *wakes = f_field(data, "wakes");
    size_t i, j, count = json_object_array_length(wakes);
    puts("HYDRA_WAKES\t1");
    for (i = 0; i < count; i++) {
        json_object *wake = json_object_array_get_idx(wakes, i), *events = f_field(wake, "events"), *last = f_field(wake, "last_check");
        const char *problem = f_string(wake, "problem") ? f_string(wake, "problem") : f_string(last, "error");
        if (problem) {
            putchar('B'); field(f_string(wake, "wake"));
            printf("\t%lld", (long long)json_object_get_int64(f_field(last, "checked_at")));
            field(problem); putchar('\n');
        }
        for (j = 0; events && j < json_object_array_length(events); j++) print_event_row(wake, json_object_array_get_idx(events, j));
    }
    puts("END");
}
static void print_removed(json_object *data) { printf("Removed wake %s. The heads it started stay.\n", f_string(data, "wake")); }

/* user: refused inside an agent's head. */
static const struct command { const char *label; int (*run)(struct call *c, json_object **data); void (*print)(json_object *data); bool user; } commands[] = {
    {"wake add", add_command, print_added, true}, {"wake send", send_command, print_taken, false}, {"wake run", run_command, print_taken, false},
    {"wake allow", allow_command, print_taken, true}, {"wake dismiss", dismiss_command, print_dismissed, true}, {"wake list", list_command, print_list, false}, {"wake tui-data", tui_command, print_tui, false},
    {"wake status", status_command, print_wake, false}, {"wake remove", remove_command, print_removed, true},
};
static const struct command *command_of(const char *name) {
    size_t i;
    for (i = 0; name && i < sizeof(commands) / sizeof(commands[0]); i++) if (!strcmp(name, commands[i].label + strlen("wake "))) return &commands[i];
    return NULL;
}
static int print_error(const struct call *c, const char *label) {
    if (c->o.json) {
        json_object *result = f_error(label, c->error.code, c->error.message);
        f_string_add(f_field(result, "error"), "recovery", c->error.next);
        (void)f_emit(result);
        json_object_put(result);
    } else {
        fprintf(stderr, "Error: %s\n", c->error.message);
        if (*c->error.next) fprintf(stderr, "Next: %s\n", c->error.next);
    }
    return 1;
}
static int print_result(const struct call *c, const struct command *command, json_object *data) {
    int status = 0;
    if (c->o.json) {
        json_object *result = f_success(command->label, json_object_get(data));
        status = f_emit(result);
        json_object_put(result);
    } else command->print(data);
    return status;
}
/* What is started here must not think it runs inside the caller's head. */
static void clean_environment(void) {
    static const char *const clear[] = {"HYDRA_PROJECT_ID", "HYDRA_HEAD_ID", "HYDRA_INSTANCE_ID", "HYDRA_STATE_DIR", "HYDRA_BRANCH", "HYDRA_WORKTREE", "HYDRA_WORKFLOW_STEP"};
    size_t i;
    for (i = 0; i < sizeof(clear) / sizeof(clear[0]); i++) unsetenv(clear[i]);
    setenv("HYDRA_NONINTERACTIVE", "1", 1);
    setenv("HYDRA_NO_SWITCH", "1", 1);
}
static int run(struct call *c, const struct command *command) {
    json_object *data = NULL;
    int status = command->user ? by_user(c) : 0;
    clean_environment();
    if (!status) status = wake_project(c->project, &c->error);
    if (!status) status = command->run(c, &data);
    status = status ? print_error(c, command->label) : print_result(c, command, data);
    json_object_put(data);
    return status;
}
int wake_main(int argc, char **argv) {
    const struct command *command = command_of(argc ? argv[0] : NULL);
    struct call *c = calloc(1, sizeof(*c));
    int status = 1;
    if (!c) return 1;
    if (parse(c, command ? argc - 1 : argc, command ? argv + 1 : argv)) status = print_error(c, command ? command->label : "wake");
    else if (!argc || c->o.help) { fputs(usage, stdout); status = argc ? 0 : 1; }
    else if (command) status = run(c, command);
    else { (void)refuse(c, "unknown wake command"); status = print_error(c, "wake"); }
    free(c);
    return status;
}
