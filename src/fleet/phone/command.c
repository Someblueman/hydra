#include "fleet/phone/phone.h"
#include "fleet/phone/phones.h"
#include "fleet/phone/serve.h"
#include "fleet/phone/tailscale.h"
#include "fleet/state/records.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define PORT 4750
#define USAGE "Usage: hydra phone [start [--port N] [--url https://HOST | --url tailscale] | pair | remove NAME | stop]\n"

static const struct f_caller by = {.command = "phone"};

static int64_t port_of(const char *directory) { int64_t port = f_record_number(directory, "port"); return port ? port : PORT; }
static bool put(const char *directory, const char *name, const char *value) { return f_record_put(directory, name, value) || f_say_failed(&by); }

/* --- where phones find it --- */

/* https://<host>, with a port or without; phones send exactly this name. */
static bool url_valid(const char *url) {
    const char *host = !strncmp(url, "https://", 8) ? url + 8 : "";
    return *host && *host != ':' && *host != '.' && strlen(host) < 256 && !host[strspn(host, "abcdefghijklmnopqrstuvwxyz0123456789.-:")];
}
/* The name of the computer in Tailscale, whatever port the address has. */
static bool names_us(const char *url, const struct tailscale *self) {
    size_t length = strlen(self->name);
    return length && !strncmp(url + 8, self->name, length) && (!url[8 + length] || url[8 + length] == ':');
}
static bool set_address(const char *directory, struct tailscale *self) {
    char url[F_PATH]; bool connected = tailscale_ask(self);
    if (!connected) memset(self, 0, sizeof(*self));
    f_record_copy(directory, "url", url, sizeof(url));
    if (!*url && !connected) return f_say_no(&by, "no_address", "connect Tailscale on this computer and on your phone (https://tailscale.com/download), or name your own proxy with --url https://HOST",
        "your phone has no way to this computer: Tailscale is not connected here");
    if (!*url && f_format(url, sizeof(url), "https://%s", self->name)) return f_say_failed(&by);
    return put(directory, "address", url) && put(directory, "login", names_us(url, self) ? self->login : "");
}
/* The command that is still to be run, when there is one. */
static void print_carrier(const char *directory, const struct tailscale *self) {
    char address[F_PATH]; int64_t port = port_of(directory);
    f_record_copy(directory, "address", address, sizeof(address));
    if (!names_us(address, self)) printf("Your proxy at %s has to pass requests on to http://127.0.0.1:%" PRId64 "\nwith their Host header unchanged.\n", address, port);
    else if (!tailscale_carries(self, port)) printf("Next: let Tailscale carry it to your own devices, once:\n  tailscale serve --bg http://127.0.0.1:%" PRId64 "\n", port);
}

/* --- hydra phone start --- */

/* To this computer only, whatever the user asks. */
static int listen_at(int64_t port) {
    struct sockaddr_in address; int one = 1, listener = socket(AF_INET, SOCK_STREAM, 0);
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET; address.sin_port = htons((uint16_t)port); address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (listener < 0) return -1;
    if (!setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) && !bind(listener, (const struct sockaddr *)&address, sizeof(address)) && !listen(listener, 16)) return listener;
    one = errno; (void)close(listener); errno = one;
    return -1;
}
static bool launch(int64_t port) {
    char *argv[] = {(char *)f_hydra, (char *)"phone", (char *)"--serve", NULL}; int listener = listen_at(port); pid_t pid;
    if (listener < 0) return f_say_no(&by, "port_in_use", "choose another with hydra phone start --port N", "port %" PRId64 " cannot be used: %s", port, strerror(errno));
    pid = f_detach("/", listener, argv);
    (void)close(listener);
    for (int i = 0; pid > 0 && i < 100 && !f_stopped; i++) { if (page_running()) return true; f_pause(50); }
    return f_say_no(&by, "not_started", "try again", "the page did not start");
}
static int show(const char *directory, const struct tailscale *self) {
    char address[F_PATH];
    page_address(address);
    if (!*address) { puts("The phone page is off. Start it with hydra phone start"); return 0; }
    printf("The phone page is on: %s\n", address);
    if (!phones_print()) puts("Phones: none yet. Pair yours with hydra phone pair");
    print_carrier(directory, self);
    return 0;
}
/* What the user wants, and what it was before where they do not say. */
static bool set_wish(const char *directory, const char *url, int64_t port) {
    if (f_mkdirs(directory)) return f_say_failed(&by);
    if (url && !put(directory, "url", strcmp(url, "tailscale") ? url : "")) return false;
    return f_record_put_number(directory, "port", port ? port : port_of(directory)) || f_say_failed(&by);
}
static int start(const char *directory, int argc, char **argv) {
    const char *url = NULL; int64_t port = 0; struct tailscale self;
    const struct f_option options[] = {{.name = "--port", .number = &port, .least = 1024, .most = 65535}, {.name = "--url", .text = &url}, {.name = NULL}};
    if (!f_options(&by, options, argc, argv)) return 2;
    if (url && strcmp(url, "tailscale") && !url_valid(url)) { (void)f_say_no(&by, "invalid_input", "give the address your phone opens, such as https://hydra.example.org", "'%s' is not an https address of a host alone", url); return 2; }
    if (!f_by_user(&by, "start the phone page", "start it yourself, in a terminal of your own")) return 1;
    if (page_running()) { (void)f_say_no(&by, "running", "stop it first with hydra phone stop", "the phone page is on already"); return 1; }
    if (!set_wish(directory, url, port) || !set_address(directory, &self) || !launch(port_of(directory))) return 1;
    return show(directory, &self);
}

/* --- the others --- */

static int stop(void) {
    pid_t pid = page_running();
    if (!pid) { puts("The phone page is off."); return 0; }
    if (kill(pid, SIGTERM)) return f_say_failed(&by) ? 0 : 1;
    /* An answer that is on its way to an agent is finished first. */
    for (int i = 0; i < 1300 && page_running(); i++) f_pause(50);
    if (page_running()) return f_say_no(&by, "running", "try again", "the phone page did not stop") ? 0 : 1;
    puts("The phone page is off. Paired phones stay paired for the next time.");
    return 0;
}
static int pair(void) {
    char address[F_PATH], code[PHONE_CODE];
    if (!f_by_user(&by, "pair a phone", "pair it yourself, in a terminal of your own")) return 1;
    page_address(address);
    if (!*address) return f_say_no(&by, "not_running", "start it with hydra phone start", "the phone page is off") ? 0 : 1;
    if (!phones_offer(code)) return f_say_failed(&by) ? 0 : 1;
    printf("On your phone, open %s\nand type this code within %d minutes: %s\n", address, PHONE_CODE_SECONDS / 60, code);
    return 0;
}
static int forget_phone(const char *name) {
    if (!phones_remove(name)) return f_say_no(&by, "unknown_phone", "run hydra phone to see them", "no phone named '%s' was removed", name) ? 0 : 1;
    printf("%s can no longer use the page.\n", name);
    return 0;
}
static int status(const char *directory) {
    struct tailscale self;
    if (!page_running() || !tailscale_ask(&self)) memset(&self, 0, sizeof(self));
    return show(directory, &self);
}
int phone_page_command(int argc, char **argv) {
    char directory[F_PATH];
    if (!phone_page_directory(directory)) return 1;
    if (!argc) return status(directory);
    if (!strcmp(argv[0], "start")) return start(directory, argc - 1, argv + 1);
    if (argc == 1 && !strcmp(argv[0], "--serve")) return page_serve();
    if (argc == 1 && !strcmp(argv[0], "stop")) return stop();
    if (argc == 1 && !strcmp(argv[0], "pair")) return pair();
    if (argc == 2 && !strcmp(argv[0], "remove")) return forget_phone(argv[1]);
    fputs(USAGE, stderr);
    return 2;
}
