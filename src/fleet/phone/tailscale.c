#include "fleet/phone/tailscale.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <inttypes.h>
#include <string.h>
#include <unistd.h>

/* The Mac app from the App Store brings its program along without a link. */
#define APP "/Applications/Tailscale.app/Contents/MacOS/Tailscale"

static bool ask(const char *program, char *const words[], struct f_capture *cap) {
    char *argv[6] = {(char *)program}; size_t n = 1;
    for (size_t i = 0; words[i] && n < 5; i++) argv[n++] = words[i];
    return !f_run(argv, NULL, 0, 10, cap) && !cap->status && !cap->timeout;
}
static bool take_self(json_object *status, struct tailscale *self) {
    json_object *own = f_field(status, "Self"), *user, *tags = f_field(own, "Tags"); const char *state = f_string(status, "BackendState"), *name = f_string(own, "DNSName"), *login; char id[32]; size_t length;
    if (!state || strcmp(state, "Running") || !name || !hydra_text_copy(self->name, sizeof(self->name), name)) return false;
    length = strlen(self->name);
    if (length && self->name[length - 1] == '.') self->name[length - 1] = '\0';
    if (json_object_is_type(tags, json_type_array) && json_object_array_length(tags)) return *self->name;
    if (f_format(id, sizeof(id), "%" PRId64, json_object_get_int64(f_field(own, "UserID")))) return false;
    user = f_field(f_field(status, "User"), id); login = f_string(user, "LoginName");
    /* Without the user it would be open to the whole tailnet: say so by failing. */
    return *self->name && login && *login && hydra_text_copy(self->login, sizeof(self->login), login);
}
bool tailscale_ask(struct tailscale *self) {
    static const char *const programs[] = {"tailscale", APP}; char *words[] = {(char *)"status", (char *)"--json", NULL}; bool found = false;
    for (size_t i = 0; i < 2 && !found; i++) {
        struct f_capture cap = {0}; json_object *status;
        if (i && access(programs[i], X_OK)) continue;
        memset(self, 0, sizeof(*self));
        if (ask(programs[i], words, &cap) && (status = f_parse(cap.out))) {
            found = take_self(status, self) && !f_copy(self->program, sizeof(self->program), programs[i]);
            json_object_put(status);
        }
        f_capture_free(&cap);
    }
    return found;
}
bool tailscale_carries(const struct tailscale *self, int64_t port) {
    char *words[] = {(char *)"serve", (char *)"status", (char *)"--json", NULL}, target[64]; struct f_capture cap = {0}; const char *at; bool found = false;
    if (!f_format(target, sizeof(target), "127.0.0.1:%" PRId64, port) && ask(self->program, words, &cap))
        for (at = cap.out; !found && (at = strstr(at, target)); at += strlen(target)) found = !strchr("0123456789", at[strlen(target)]);
    f_capture_free(&cap);
    return found;
}
