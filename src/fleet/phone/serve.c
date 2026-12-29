#include "fleet/phone/serve.h"
#include "fleet/phone/http.h"
#include "fleet/phone/phones.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include "fleet/transport/server.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define AT_ONCE 16
#define COOKIE "__Host-hydra-phone="
#define YEAR "31536000"
#define JSON "application/json"

struct page { char directory[F_PATH], address[F_PATH], login[512], port[16]; };

/* --- the process that serves --- */

static int lock_file(struct flock *lock) {
    char directory[F_PATH], path[F_PATH];
    memset(lock, 0, sizeof(*lock));
    lock->l_type = F_WRLCK; lock->l_whence = SEEK_SET;
    if (!phone_page_directory(directory) || f_path(path, sizeof(path), directory, "lock")) return -1;
    return open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
}
/* The system names the process that holds the lock, and drops it with that. */
pid_t page_running(void) {
    struct flock lock; char directory[F_PATH]; int file; pid_t pid = 0;
    if (!phone_page_directory(directory) || !f_record_file(directory, "lock") || (file = lock_file(&lock)) < 0) return 0;
    if (!fcntl(file, F_GETLK, &lock) && lock.l_type != F_UNLCK) pid = lock.l_pid;
    (void)close(file);
    return pid;
}
void page_address(char out[F_PATH]) {
    char directory[F_PATH];
    *out = '\0';
    if (page_running() && phone_page_directory(directory)) f_record_copy(directory, "address", out, F_PATH);
}

/* --- who may ask --- */

static const char *host_of(const char *address) { const char *host = strstr(address, "://"); return host ? host + 3 : ""; }
/* Another site can make a browser send requests here, also under a name of its
 * own that leads to this computer. So the name and, for whatever changes
 * something, the page it comes from must be ours. */
static bool ours(const struct page *page, const struct http_request *request) {
    static const char *const names[] = {"127.0.0.1", "localhost"}; char host[64], origin[F_PATH]; bool local = false, known = false;
    for (size_t i = 0; i < 2 && !local; i++) local = !f_format(host, sizeof(host), "%s:%s", names[i], page->port) && !strcmp(host, request->host);
    if (local) known = !request->forwarded;
    else known = *request->host && !strcmp(request->host, host_of(page->address)) && (!*page->login || !strcmp(page->login, request->login));
    if (!known || !strcmp(request->method, "GET")) return known;
    return !f_format(origin, sizeof(origin), "%s://%s", local ? "http" : "https", request->host) && !strcmp(origin, request->origin) && !strcmp(request->type, JSON);
}
/* The cookie holds <name>.<secret>. */
static bool paired(const struct http_request *request) {
    const char *cookie = strstr(request->cookie, COOKIE); char value[F_RECORD_NAME + PHONE_SECRET + 1], *secret; size_t length;
    if (!cookie || (cookie != request->cookie && cookie[-1] != ' ' && cookie[-1] != ';')) return false;
    cookie += strlen(COOKIE); length = strcspn(cookie, ";");
    if (length >= sizeof(value)) return false;
    memcpy(value, cookie, length); value[length] = '\0';
    if (!(secret = strchr(value, '.'))) return false;
    *secret++ = '\0';
    return phones_known(value, secret);
}

/* --- what it answers --- */

static void answer_json(int socket, int status, json_object *result, const char *cookie) {
    const char *text = result ? json_object_to_json_string_ext(result, JSON_C_TO_STRING_PLAIN) : NULL;
    (void)http_write(socket, &(struct http_answer){.status = status, .type = JSON, .cookie = cookie, .body = text ? text : "{\"ok\":false}"});
    json_object_put(result);
}
static void refuse(int socket, int status, const char *code, const char *message) { answer_json(socket, status, f_error("phone", code, message), NULL); }
static void answer_lines(int socket, const char *type, const char *const lines[]) {
    struct hydra_text text = {0}; char *whole;
    for (size_t i = 0; lines[i]; i++) hydra_text_format(&text, "%s\n", lines[i]);
    whole = hydra_text_take(&text);
    if (whole) (void)http_write(socket, &(struct http_answer){.status = 200, .type = type, .body = whole});
    free(whole);
}
static bool answer_page(int socket, const char *path) {
    static const struct { const char *path, *type; const char *const *lines; } files[] = {
        {"/", "text/html; charset=utf-8", page_html}, {"/page.css", "text/css; charset=utf-8", page_css}, {"/page.js", "text/javascript; charset=utf-8", page_js}};
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) if (!strcmp(path, files[i].path)) { answer_lines(socket, files[i].type, files[i].lines); return true; }
    return false;
}

/* The heads that run, of every project. */
static bool runs(json_object *head) {
    const char *desired = f_string(head, "desired_state");
    return desired && !strcmp(desired, "running") && f_string(head, "project_path") && f_string(head, "branch") && f_string(head, "head_id");
}
static json_object *heads(json_object *listing) {
    json_object *all = f_field(f_field(listing, "data"), "heads"), *shown;
    if (!json_object_is_type(all, json_type_array)) return f_error("phone", "state_unavailable", "the agents of this computer could not be read");
    shown = json_object_new_array();
    for (size_t i = 0; i < json_object_array_length(all); i++) {
        json_object *head = json_object_array_get_idx(all, i), *item; const char *project = f_string(head, "project_path"), *name = project ? strrchr(project, '/') : NULL;
        if (!runs(head)) continue;
        item = json_object_new_object();
        f_string_add(item, "id", f_string(head, "head_id")); f_string_add(item, "branch", f_string(head, "branch")); f_string_add(item, "project", name ? name + 1 : project);
        f_copy_field(item, "wait", head, "waiting");
        json_object_array_add(shown, item);
    }
    return f_success("phone", shown);
}
/* Borrowed from the listing. */
static json_object *find(json_object *listing, const char *id) {
    json_object *all = f_field(f_field(listing, "data"), "heads");
    for (size_t i = 0; id && json_object_is_type(all, json_type_array) && i < json_object_array_length(all); i++) {
        json_object *head = json_object_array_get_idx(all, i);
        if (runs(head) && !strcmp(f_string(head, "head_id"), id)) return head;
    }
    return NULL;
}
static json_object *no_head(void) { return f_error("phone", "wait_ended", "that agent does not run any more"); }
/* The same requests that another computer can make over SSH. */
static json_object *look(json_object *head, const char *action, const char *lines) {
    json_object *request, *args, *result;
    if (!head) return no_head();
    request = json_object_new_object(); args = json_object_new_array();
    f_int_add(request, "protocol", F_PROTOCOL); f_string_add(request, "action", action); f_string_add(request, "project", f_string(head, "project_path"));
    json_object_array_add(args, json_object_new_string(f_string(head, "branch")));
    if (lines) json_object_array_add(args, json_object_new_string(lines));
    json_object_object_add(request, "args", args);
    result = f_serve(request);
    json_object_put(request);
    return result;
}

/* hydra reply, with a text on its standard input: every user of the computer
 * can read arguments. */
static json_object *run_reply(json_object *head, char *const argv[], const char *text) {
    struct f_capture cap = {0}; json_object *result = NULL;
    if (chdir(f_string(head, "project_path"))) return f_error("phone", "invalid_project", "the project is not there any more");
    if (!f_run(argv, text, strlen(text), 60, &cap)) result = f_parse(cap.out);
    if (result && !json_object_is_type(f_field(result, "ok"), json_type_boolean)) { json_object_put(result); result = NULL; }
    f_capture_free(&cap);
    return result ? result : f_error("phone", "unconfirmed", "it is not known whether the agent got it");
}
#define MOST_ANSWERS 16
static bool given_answers(json_object *answers, char *argv[], size_t n) {
    size_t count = json_object_is_type(answers, json_type_array) ? json_object_array_length(answers) : 0;
    if (!count || count > MOST_ANSWERS) return false;
    for (size_t i = 0; i < count; i++) {
        const char *answer = f_text(json_object_array_get_idx(answers, i));
        if (!answer || !*answer) return false;
        argv[n++] = (char *)"--answer"; argv[n++] = (char *)answer;
    }
    return true;
}
/* The options for an answer; false when it is not one. */
static bool answer_words(json_object *body, char *argv[], size_t n, const char **text) {
    const char *how = f_string(body, "how"), *said = f_string(body, "text"); bool deny;
    *text = "";
    if (!how) return false;
    if (!strcmp(how, "allow")) { argv[n] = (char *)"--allow"; return true; }
    if (!strcmp(how, "answer")) return given_answers(f_field(body, "answers"), argv, n);
    if (!(deny = !strcmp(how, "deny")) && strcmp(how, "say") != 0) return false;
    if (deny) argv[n++] = (char *)"--deny";
    if (!said || !*said) return deny;
    argv[n] = (char *)"--stdin"; *text = said;
    return true;
}
static json_object *reply(json_object *listing, json_object *body) {
    json_object *head = find(listing, f_string(body, "head")); const char *wait = f_string(body, "wait"), *text;
    char *argv[7 + 2 * MOST_ANSWERS] = {(char *)f_hydra, (char *)"reply", (char *)"--json"};
    if (!wait || !*wait) return f_error("phone", "invalid_input", "an answer names what it is for");
    if (!head) return no_head();
    argv[3] = (char *)"--wait"; argv[4] = (char *)wait; argv[5] = (char *)f_string(head, "branch");
    if (!answer_words(body, argv, 6, &text)) return f_error("phone", "invalid_input", "that is not an answer");
    return run_reply(head, argv, text);
}
static void pair(int socket, json_object *body) {
    char name[F_RECORD_NAME], secret[PHONE_SECRET], cookie[512]; const char *code = f_string(body, "code"), *wish = f_string(body, "name"); json_object *data;
    switch (phones_pair(code ? code : "", wish ? wish : "", name, secret)) {
    case PAIRED: break;
    case PAIR_WRONG: refuse(socket, 200, "wrong_code", "That is not the code. Look at it again."); return;
    case PAIR_NONE: refuse(socket, 200, "no_code", "There is no code to use now. Run hydra phone pair on your computer for a new one."); return;
    default: refuse(socket, 200, "state_unavailable", "This phone could not be saved. Try again."); return;
    }
    if (f_format(cookie, sizeof(cookie), COOKIE "%s.%s; Path=/; Max-Age=" YEAR "; Secure; HttpOnly; SameSite=Strict", name, secret)) return;
    data = json_object_new_object(); f_string_add(data, "name", name);
    answer_json(socket, 200, f_success("phone", data), cookie);
}
/* Everything a phone can ask for. */
static json_object *ask(const char *path) {
    json_object *listing = f_listing(true), *result = NULL;
    if (!strcmp(path, "/heads")) result = heads(listing);
    else if (!strncmp(path, "/ask/", 5)) result = look(find(listing, path + 5), "reply", NULL);
    else if (!strncmp(path, "/tail/", 6)) result = look(find(listing, path + 6), "tail", "60");
    json_object_put(listing);
    return result;
}
static void post(int socket, const struct http_request *request) {
    bool pairs = !strcmp(request->path, "/pair"); json_object *body, *listing;
    if (!pairs && !paired(request)) { refuse(socket, 401, "unpaired", "This phone is not paired."); return; }
    if (!pairs && strcmp(request->path, "/reply")) { refuse(socket, 404, "not_found", "There is nothing here."); return; }
    if (!(body = f_parse(request->body))) { refuse(socket, 400, "invalid_input", "That is not JSON."); return; }
    if (pairs) pair(socket, body);
    else { listing = f_listing(true); answer_json(socket, 200, reply(listing, body), NULL); json_object_put(listing); }
    json_object_put(body);
}
static void get(int socket, const struct http_request *request) {
    json_object *result;
    if (answer_page(socket, request->path)) return;
    if (!paired(request)) { refuse(socket, 401, "unpaired", "This phone is not paired."); return; }
    if ((result = ask(request->path))) answer_json(socket, 200, result, NULL);
    else refuse(socket, 404, "not_found", "There is nothing here.");
}
static void go_on(int number) { (void)number; }
static void serve_one(const struct page *page, int socket) {
    static struct http_request request; int problem = http_read(socket, &request);
    /* A stop ends the wait for a request, but not an answer on its way to an agent. */
    (void)signal(SIGTERM, go_on);
    if (problem < 0 || f_stopped) return;
    if (problem) refuse(socket, problem, "invalid_request", "That request is not understood.");
    else if (!ours(page, &request)) refuse(socket, 403, "forbidden", "This page is not for you, or not at this address.");
    else if (!strcmp(request.method, "GET")) get(socket, &request);
    else if (!strcmp(request.method, "POST")) post(socket, &request);
    else refuse(socket, 405, "invalid_request", "That request is not understood.");
}

/* --- the loop --- */

/* Each request has a process of its own, as each has over SSH: one that takes
 * long, or goes wrong, stops no other. */
struct workers { pid_t pid[AT_ONCE]; size_t count; };
/* A worker leaves the port alone, so that it is free once the page is off. */
static void work(const struct page *page, int socket) {
    int nothing = open("/dev/null", O_RDONLY);
    if (nothing >= 0 && dup2(nothing, STDIN_FILENO) == STDIN_FILENO) serve_one(page, socket);
    _exit(0);
}
static void take(const struct page *page, struct workers *workers) {
    int socket = accept(STDIN_FILENO, NULL, NULL); pid_t child;
    if (socket < 0) { if (errno == EMFILE || errno == ENFILE) f_pause(200); return; }
    (void)fcntl(socket, F_SETFD, FD_CLOEXEC); (void)fcntl(socket, F_SETFL, 0);
    if (workers->count >= AT_ONCE) refuse(socket, 503, "busy", "Your computer is busy. Try again.");
    else if (!(child = fork())) work(page, socket);
    else if (child > 0) workers->pid[workers->count++] = child;
    (void)close(socket);
}
static void reap(struct workers *workers, int options) {
    for (size_t i = 0; i < workers->count;) {
        pid_t ended = waitpid(workers->pid[i], NULL, options);
        if (!ended || (ended < 0 && errno == EINTR)) { i++; continue; }
        workers->pid[i] = workers->pid[--workers->count];
    }
}
int page_serve(void) {
    struct page page; struct flock lock; struct workers workers = {.count = 0}; int file = lock_file(&lock);
    if (file < 0 || fcntl(file, F_SETLK, &lock) || !phone_page_directory(page.directory)) return 1;
    f_record_copy(page.directory, "address", page.address, sizeof(page.address)); f_record_copy(page.directory, "login", page.login, sizeof(page.login)); f_record_copy(page.directory, "port", page.port, sizeof(page.port));
    (void)fcntl(STDIN_FILENO, F_SETFL, O_NONBLOCK);
    while (!f_stopped) {
        struct pollfd wait = {.fd = STDIN_FILENO, .events = POLLIN};
        if (poll(&wait, 1, 1000) > 0) take(&page, &workers);
        reap(&workers, WNOHANG);
    }
    (void)close(STDIN_FILENO);
    for (size_t i = 0; i < workers.count; i++) (void)kill(workers.pid[i], SIGTERM);
    while (workers.count) reap(&workers, 0);
    (void)close(file);
    return 0;
}
