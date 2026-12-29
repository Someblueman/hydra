#include "fleet/phone/http.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include "hydra_text.h"
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define HEAD 16384U
#define PATIENCE 10000           /* ms for a whole request */

/* --- reading --- */

/* Up to size bytes before the deadline; 0 at the end, -1 when it is not to be had. */
static ssize_t some(int socket, char *out, size_t size, long until) {
    for (;;) {
        struct pollfd wait = {.fd = socket, .events = POLLIN}; long left = until - f_milliseconds(); int ready; ssize_t count;
        if (left <= 0 || f_stopped) return -1;
        ready = poll(&wait, 1, (int)left);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) return -1;
        count = recv(socket, out, size, 0);
        if (count >= 0 || errno != EINTR) return count;
    }
}
/* METHOD path HTTP/1.1, the path without a query. */
static bool take_first(struct http_request *request, char *line) {
    char *path = strchr(line, ' '), *version = path ? strchr(path + 1, ' ') : NULL;
    if (!version) return false;
    *path++ = '\0'; *version++ = '\0';
    path[strcspn(path, "?")] = '\0';
    return !strncmp(version, "HTTP/1.", 7) && *path == '/' && hydra_text_copy(request->method, sizeof(request->method), line) && hydra_text_copy(request->path, sizeof(request->path), path);
}
static bool take_length(const char *value, size_t *length, bool *known) {
    if (*known || !*value || strlen(value) > 9 || value[strspn(value, "0123456789")]) return false;
    *length = (size_t)strtoul(value, NULL, 10); *known = true;
    return true;
}
/* A header that is looked at may be there once. */
static bool take_header(struct http_request *request, char *line, bool *known) {
    const struct { const char *name; char *out; size_t size; } kept[] = {
        {"Host", request->host, sizeof(request->host)}, {"Origin", request->origin, sizeof(request->origin)}, {"Cookie", request->cookie, sizeof(request->cookie)},
        {"Content-Type", request->type, sizeof(request->type)}, {"Tailscale-User-Login", request->login, sizeof(request->login)}};
    char *value = strchr(line, ':');
    if (!value || value == line || strcspn(line, " \t") < (size_t)(value - line)) return false;
    *value++ = '\0'; value += strspn(value, " \t");
    for (size_t end = strlen(value); end && strchr(" \t", value[end - 1]); end--) value[end - 1] = '\0';
    if (!strcasecmp(line, "Transfer-Encoding")) return false;
    if (!strcasecmp(line, "Content-Length")) return take_length(value, &request->length, known);
    if (!strncasecmp(line, "X-Forwarded-", 12) || !strcasecmp(line, "Forwarded") || !strncasecmp(line, "Tailscale-", 10)) request->forwarded = true;
    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i++)
        if (!strcasecmp(line, kept[i].name)) return !*kept[i].out && hydra_text_copy(kept[i].out, kept[i].size, value);
    return true;
}
static bool take_head(struct http_request *request, char *head) {
    bool first = true, known = false;
    for (char *line = head, *next; line; line = next) {
        if ((next = strstr(line, "\r\n"))) { *next = '\0'; next += 2; }
        if (line[strcspn(line, "\r\n")]) return false;
        if (!(first ? take_first(request, line) : take_header(request, line, &known))) return false;
        first = false;
    }
    return *request->host;
}
/* The head up to its empty line; *end is where the body begins. */
static int read_head(int socket, char head[HEAD + 1], size_t *used, char **end, long until) {
    for (*used = 0, *end = NULL; !*end;) {
        ssize_t count;
        if (*used == HEAD) return 431;
        if ((count = some(socket, head + *used, HEAD - *used, until)) <= 0) return -1;
        *used += (size_t)count; head[*used] = '\0';
        *end = strstr(head, "\r\n\r\n");
        if (!*end && strlen(head) < *used) return 400;
    }
    **end = '\0'; *end += 4;
    return 0;
}
int http_read(int socket, struct http_request *request) {
    char head[HEAD + 1], *body; size_t used, had; long until = f_milliseconds() + PATIENCE; int problem;
    memset(request, 0, sizeof(*request));
    if ((problem = read_head(socket, head, &used, &body, until))) return problem;
    if (!take_head(request, head)) return 400;
    if (request->length > HTTP_BODY) return 413;
    if ((had = used - (size_t)(body - head)) > request->length) return 400;
    memcpy(request->body, body, had);
    while (had < request->length) {
        ssize_t count = some(socket, request->body + had, request->length - had, until);
        if (count <= 0) return -1;
        had += (size_t)count;
    }
    return strlen(request->body) == request->length ? 0 : 400;
}

/* --- answering --- */

static const char *words(int status) {
    static const struct { int status; const char *words; } known[] = {{200, "OK"}, {400, "Bad Request"}, {401, "Unauthorized"}, {403, "Forbidden"}, {404, "Not Found"}, {405, "Method Not Allowed"},
        {413, "Content Too Large"}, {431, "Request Header Fields Too Large"}, {503, "Service Unavailable"}};
    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) if (known[i].status == status) return known[i].words;
    return "Internal Server Error";
}
bool http_write(int socket, const struct http_answer *answer) {
    struct hydra_text text = {0}; char *whole; bool done;
    hydra_text_format(&text, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n", answer->status, words(answer->status), answer->type, strlen(answer->body));
    /* Nothing from elsewhere is loaded or run, and no other page may show this one. */
    hydra_text_add(&text, "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\nCross-Origin-Resource-Policy: same-origin\r\nX-Frame-Options: DENY\r\n"
        "Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n");
    if (answer->cookie) hydra_text_format(&text, "Set-Cookie: %s\r\n", answer->cookie);
    hydra_text_add(&text, "\r\n"); hydra_text_add(&text, answer->body);
    whole = hydra_text_take(&text);
    done = whole && !f_write_all(socket, whole, strlen(whole));
    free(whole);
    /* Closing at once could throw away what the other side has not read yet. */
    if (done && !shutdown(socket, SHUT_WR)) { char rest[256]; long until = f_milliseconds() + 1000; while (some(socket, rest, sizeof(rest), until) > 0) continue; }
    return done;
}
