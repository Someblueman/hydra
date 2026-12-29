#include "fleet/phone/phone.h"
#include "fleet/phone/serve.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define AFTER 20             /* seconds, unless the user says otherwise */
#define SERVER "https://ntfy.sh/"
#define TOPIC "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-"

static const struct f_caller by = {.command = "notify"};

/* --- the settings --- */

static bool where(char directory[F_PATH]) { return !f_path(directory, F_PATH, f_home, "phone"); }
static bool forget(const char *directory, const char *name) {
    char path[F_PATH];
    return !f_path(path, sizeof(path), directory, name) && (!unlink(path) || errno == ENOENT);
}
static bool keep(const char *directory, const char *name, const char *value) { return value && *value ? f_record_put(directory, name, value) : forget(directory, name); }
static int64_t patience(const char *directory) { return f_record_has(directory, "after") ? f_record_number(directory, "after") : AFTER; }

void phone_target(char out[F_PATH]) {
    char directory[F_PATH];
    *out = '\0';
    if (!where(directory) || !f_record_has(directory, "on")) return;
    f_record_copy(directory, "command", out, F_PATH);
    if (!*out) f_record_copy(directory, "address", out, F_PATH);
}

/* https://<server>/<topic>. Plain http only to this computer: the topic is all
 * that keeps others from reading along. */
static bool address_valid(const char *address) {
    static const char *const starts[] = {"https://", "http://127.0.0.1", "http://localhost"}; const char *server = NULL, *topic = strrchr(address, '/');
    size_t length = topic ? strlen(topic + 1) : 0;
    for (size_t i = 0; i < 3; i++) if (!strncmp(address, starts[i], strlen(starts[i]))) server = address + strlen(i ? "http://" : starts[i]);
    if (!server || topic <= server || !length || length > 64 || topic[1 + strspn(topic + 1, TOPIC)]) return false;
    /* After the name of this computer only a port. */
    if (address[4] == ':' && server[9] != ':' && server[9] != '/') return false;
    return strlen(address) < 1024 && !address[strspn(address, TOPIC ".:/[]%~")];
}
/* A topic that nobody can guess: ntfy has no other lock on it. */
static bool address_new(char address[F_PATH]) {
    FILE *random = fopen("/dev/urandom", "rb"); unsigned char bytes[12]; bool done; size_t at = strlen(SERVER "hydra-");
    if (!random) return false;
    done = fread(bytes, 1, sizeof(bytes), random) == sizeof(bytes) && !f_copy(address, F_PATH, SERVER "hydra-");
    (void)fclose(random);
    for (size_t i = 0; done && i < sizeof(bytes); i++) done = !f_format(address + at + 2 * i, 3, "%02x", bytes[i]);
    return done;
}

/* --- sending --- */

/* A text between double quotes in curl's configuration. */
static void add_quoted(struct hydra_text *out, const char *text) {
    hydra_text_add(out, "\"");
    for (; *text; text++) hydra_text_format(out, *text == '"' || *text == '\\' ? "\\%c" : "%c", *text);
    hydra_text_add(out, "\"\n");
}
/* What curl is told, on its standard input: arguments are there for every user
 * of the computer to read. The topic is a member, as ntfy takes JSON at the
 * server's own address. */
static char *request_text(const char *directory, const char *address, const char *title, const char *message) {
    struct hydra_text text = {0}, body = {0}; char server[F_PATH], page[F_PATH], token[1024], header[1100], *json; const char *topic = strrchr(address, '/') + 1;
    f_record_copy(directory, "token", token, sizeof(token));
    if (f_copy(server, sizeof(server), address) || f_format(header, sizeof(header), "Authorization: Bearer %s", token)) return NULL;
    server[topic - address] = '\0';
    hydra_text_add(&body, "{\"topic\":"); f_add_json(&body, topic);
    hydra_text_add(&body, ",\"title\":"); f_add_json(&body, title);
    hydra_text_add(&body, ",\"message\":"); f_add_json(&body, message);
    /* A tap on the alert opens the page to answer from. */
    page_address(page);
    if (*page) { hydra_text_add(&body, ",\"click\":"); f_add_json(&body, page); }
    hydra_text_add(&body, "}");
    if (!(json = hydra_text_take(&body))) return NULL;
    hydra_text_add(&text, "url = "); add_quoted(&text, server);
    hydra_text_add(&text, "header = \"Content-Type: application/json\"\n");
    if (*token) { hydra_text_add(&text, "header = "); add_quoted(&text, header); }
    hydra_text_add(&text, "data-raw = "); add_quoted(&text, json);
    free(json);
    return hydra_text_take(&text);
}
/* Why a program failed, to free: the last line it wrote. */
static char *reason(const struct f_capture *cap, const char *program) {
    struct hydra_text text = {0}; const char *line = cap->err ? cap->err : ""; size_t length = strlen(line);
    while (length && line[length - 1] == '\n') length--;
    for (size_t at = length; at; at--) if (line[at - 1] == '\n') { line += at; length -= at; break; }
    if (cap->timeout) hydra_text_format(&text, "%s took too long", program);
    else if (length) hydra_text_format(&text, "%.*s", length < 400 ? (int)length : 400, line);
    else hydra_text_format(&text, "%s ended with status %d", program, cap->status);
    return hydra_text_take(&text);
}
/* NULL when it was sent, else why it was not, to free. */
static char *send_with(char *const argv[], const char *input) {
    struct f_capture cap = {0}; char *problem = NULL;
    if (f_run(argv, input, strlen(input), 60, &cap)) problem = strdup("the program that sends it could not be started");
    else if (cap.status || cap.timeout) problem = reason(&cap, argv[0]);
    f_capture_free(&cap);
    return problem;
}
/* Sends an alert, and keeps why when it could not be sent. The result is that
 * of send_with. */
static char *alert(const char *directory, const char *title, const char *message) {
    char target[F_PATH], *text, *problem;
    char *curl[] = {(char *)"curl", (char *)"-q", (char *)"-fsS", (char *)"--proto", (char *)"=http,https", (char *)"--max-time", (char *)"15", (char *)"--retry", (char *)"2", (char *)"-o", (char *)"/dev/null", (char *)"-K", (char *)"-", NULL};
    char *own[] = {target, (char *)title, (char *)message, NULL};
    f_record_copy(directory, "command", target, sizeof(target));
    if (*target) problem = send_with(own, "");
    else {
        f_record_copy(directory, "address", target, sizeof(target));
        text = address_valid(target) ? request_text(directory, target, title, message) : NULL;
        problem = text ? send_with(curl, text) : strdup("there is no address to send it to");
        free(text);
    }
    for (char *at = problem; at && *at; at++) if ((unsigned char)*at < ' ') *at = ' ';
    if (!keep(directory, "problem", problem)) fputs("Warning: the result of the alert was not recorded\n", stderr);
    return problem;
}

/* --- an agent that waits --- */

void phone_wait(const struct instance *instance, const struct waiting *wait) {
    char directory[F_PATH], since[32]; int input;
    char *argv[] = {(char *)f_hydra, (char *)"notify", (char *)"--phone-wait", (char *)instance->head.project, (char *)instance->head.id, (char *)instance->id, since, (char *)wait->kind, (char *)wait->key, NULL};
    if (!where(directory) || !f_record_has(directory, "on") || (!strcmp(wait->kind, "turn") && !f_record_has(directory, "turns"))) return;
    if (f_format(since, sizeof(since), "%" PRId64, wait->since) || (input = open("/dev/null", O_RDONLY | O_CLOEXEC)) < 0) return;
    /* The reader of an agent's output lives on, and its earlier alerts have ended. */
    while (waitpid(-1, NULL, WNOHANG) > 0) continue;
    if (f_detach("/", input, argv) < 0) fputs("Warning: the alert for the phone could not be started\n", stderr);
    (void)close(input);
}
int phone_wait_command(int argc, char **argv) {
    static struct instance instance; char directory[F_PATH], root[F_PATH], message[640], *branch, *problem; const char *needs, *name; int failed;
    if (argc != 6 || !instance_of(&instance, argv[0], argv[1], argv[2]) || !where(directory)) return 1;
    f_pause((long)(patience(directory) * 1000));
    if (f_stopped || !f_record_has(directory, "on") || !instance_current(&instance) || !record_open(&instance, argv[3], argv[5])) return 0;
    needs = !strcmp(argv[4], "question") ? "has a question for you" : !strcmp(argv[4], "turn") ? "finished its turn" : "needs your permission";
    f_project_root(instance.head.project, root);
    name = strrchr(root, '/'); name = name && name[1] ? name + 1 : "Hydra";
    branch = f_head_field(&instance.head, "branch");
    if (!branch || f_format(message, sizeof(message), "%s %s", *branch ? branch : instance.head.id, needs)) { free(branch); return 1; }
    free(branch);
    problem = alert(directory, name, message);
    failed = problem != NULL;
    free(problem);
    return failed;
}

/* --- hydra notify phone --- */

static int show(const char *directory) {
    char target[F_PATH], problem[512]; int64_t after = patience(directory); bool command = f_record_has(directory, "command");
    phone_target(target);
    if (!*target) { puts("Phone alerts are off. Turn them on with hydra notify phone on"); return 0; }
    printf("Phone alerts are on for every project on this computer.\n%s %s\n", command ? "Sent by:" : "Sent to:", target);
    printf("When:    an agent %s for %" PRId64 " seconds%s\n", f_record_has(directory, "turns") ? "needs you or finished its turn, and nobody answered" : "needs you and nobody answered", after, after ? "" : " (at once)");
    f_record_copy(directory, "problem", problem, sizeof(problem));
    if (*problem) printf("Problem: the last alert was not sent: %s\n", problem);
    return 0;
}
static bool read_token(char token[1024]) {
    size_t length = 0;
    if (f_read_fd(STDIN_FILENO, token, 1023, &length)) return false;
    token[strcspn(token, "\r\n")] = '\0';
    for (const char *at = token; *at; at++) if (*at <= ' ' || *at > '~') return false;
    return *token;
}
struct wish { const char *address, *command, *turns; int64_t after; bool token, fresh; };
/* Where alerts go from now on. A token belongs to one server and never follows
 * to another. */
static bool set_address(const char *directory, const char *address, const char *token) {
    char known[F_PATH];
    f_record_copy(directory, "address", known, sizeof(known));
    if (strcmp(address, known) && !forget(directory, "token")) return false;
    return keep(directory, "address", address) && forget(directory, "command") && (!*token || keep(directory, "token", token));
}
static bool set_target(const char *directory, const struct wish *wish) {
    char fresh[F_PATH], token[1024] = ""; bool known = f_record_has(directory, "address") || f_record_has(directory, "command"), done = true;
    if (wish->token && !read_token(token)) return f_say_no(&by, "invalid_input", "give the token on standard input: printf %s \"$TOKEN\" | hydra notify phone on ADDRESS --token-stdin", "there is no usable token on standard input");
    if (wish->command) done = keep(directory, "command", wish->command) && forget(directory, "address") && forget(directory, "token");
    else if (wish->address) done = set_address(directory, wish->address, token);
    else if (wish->fresh || !known) done = address_new(fresh) && set_address(directory, fresh, "");
    return done || f_say_failed(&by);
}
static bool wish_valid(const struct wish *wish) {
    if (wish->address && !address_valid(wish->address)) return f_say_no(&by, "invalid_input", "give an address such as https://ntfy.sh/my-topic, or none for a new one", "'%s' is not the https address of an ntfy topic", wish->address);
    if (wish->command && (*wish->command != '/' || access(wish->command, X_OK) || strchr(wish->command, '\n'))) return f_say_no(&by, "invalid_input", "give the full path of a program", "'%s' is not a program that can be run", wish->command);
    if ((wish->address != NULL) + (wish->command != NULL) + wish->fresh > 1) return f_say_no(&by, "invalid_input", "choose one", "an address, --command and --new exclude each other");
    if (wish->token && !wish->address) return f_say_no(&by, "invalid_input", "name the server's topic too", "--token-stdin needs an address");
    return true;
}
/* When alerts are sent, and that they are. */
static bool set_rest(const char *directory, const struct wish *wish) {
    if (wish->turns && !keep(directory, "turns", !strcmp(wish->turns, "yes") ? "yes" : "")) return f_say_failed(&by);
    if (wish->after >= 0 && !f_record_put_number(directory, "after", wish->after)) return f_say_failed(&by);
    return (keep(directory, "problem", "") && f_record_put(directory, "on", "yes")) || f_say_failed(&by);
}
static int turn_on(const char *directory, int argc, char **argv) {
    static const char *const words[] = {"yes", "no", NULL}; struct wish wish = {.after = -1};
    const struct f_option options[] = {{.name = "--command", .text = &wish.command}, {.name = "--turns", .text = &wish.turns, .words = words}, {.name = "--after", .number = &wish.after, .least = 0, .most = 3600},
        {.name = "--token-stdin", .flag = &wish.token}, {.name = "--new", .flag = &wish.fresh}, {.name = NULL}};
    if (!f_options_among(&by, options, &argc, argv)) return 2;
    if (argc > 1) { fputs("Usage: hydra notify phone on [ADDRESS [--token-stdin] | --new | --command PROGRAM] [--turns yes|no] [--after SECONDS]\n", stderr); return 2; }
    if (argc) wish.address = argv[0];
    if (!wish_valid(&wish)) return 2;
    if (f_mkdirs(directory)) return f_say_failed(&by) ? 0 : 1;
    if (!set_target(directory, &wish) || !set_rest(directory, &wish)) return 1;
    (void)show(directory);
    if (!f_record_has(directory, "command")) puts("\nInstall the ntfy app on your phone and subscribe to this address. Whoever knows it can read\nthe alerts, which name the project and the branch.");
    puts("Then try it: hydra notify test phone");
    return 0;
}
int phone_command(int argc, char **argv) {
    char directory[F_PATH];
    if (!where(directory)) return 1;
    if (!argc) return show(directory);
    if (!strcmp(argv[0], "on")) return turn_on(directory, argc - 1, argv + 1);
    if (strcmp(argv[0], "off") || argc > 1) { fputs("Usage: hydra notify phone [on|off]\n", stderr); return 2; }
    if (!forget(directory, "on")) return f_say_failed(&by) ? 0 : 1;
    puts("Phone alerts are off. hydra notify phone on uses the same address again.");
    return 0;
}
int phone_test(void) {
    char directory[F_PATH], target[F_PATH], *problem;
    phone_target(target);
    if (!*target || !where(directory)) { fputs("Error: phone alerts are off\nNext: turn them on with hydra notify phone on\n", stderr); return 1; }
    problem = alert(directory, "Hydra", "This is a test. Alerts reach your phone.");
    if (!problem) { puts("Sent. It should be on your phone in a few seconds."); return 0; }
    fprintf(stderr, "Error: the alert was not sent: %s\n", problem);
    free(problem);
    return 1;
}
