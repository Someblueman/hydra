#include "fleet/transport/reply.h"
#include "fleet/support/json.h"
#include <string.h>

/* Notes one option; its length in arguments, or 0 for one that is not known.
 * --stdin has no counterpart: the request is the remote's input. */
static size_t reply_option(const char *arg, struct f_reply *reply, bool *wait) {
    static const char *const answers[] = {"--allow", "--deny", "--answer", NULL}, *const valued[] = {"--wait", "--kind", "--answer", NULL};
    if (f_listed(answers, arg)) reply->answers = true;
    if (!f_listed(valued, arg)) return f_listed(answers, arg) ? 1 : 0;
    if (!strcmp(arg, "--wait")) *wait = true;
    return 2;
}
static bool named(json_object *value) {
    const char *text = f_text(value);
    return text && text[0];
}
struct f_reply f_reply_read(json_object *args) {
    size_t i, length, count = json_object_is_type(args, json_type_array) ? json_object_array_length(args) : 0;
    struct f_reply reply = {false, false}; bool wait = false;
    const char *branch = count ? f_text(json_object_array_get_idx(args, 0)) : NULL;
    if (!branch || !branch[0] || branch[0] == '-') return reply;
    for (i = 1; i < count; i += length) {
        const char *arg = f_text(json_object_array_get_idx(args, i));
        if (arg && !strcmp(arg, "--")) { reply.answers = true; break; }
        length = reply_option(arg, &reply, &wait);
        if (!length || i + length > count) return reply;
        /* An empty --wait, as from an unset variable, would name whatever waits by then. */
        if (length == 2 && strcmp(arg, "--answer") && !named(json_object_array_get_idx(args, i + 1))) return reply;
    }
    reply.valid = wait || !reply.answers;
    return reply;
}
