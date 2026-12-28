#include "fleet/transport/refresh.h"
#include "fleet/fleet.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/sha256.h"
#include "fleet/support/shape.h"
#include "fleet/task/task.h"
#include "fleet/transport/server.h"
#include "fleet/transport/standing.h"
#include <string.h>
#include <time.h>

/* The host was not reached, or would not let us in: asking in another way ends
 * the same. */
static const char *const no_answer[] = {"offline", "timeout", "cancelled", "host_key_failed", "authentication_failed", NULL};

/* An overview says when it was made, at the top and in each task. That is the
 * only thing in an answer that differs when nothing changed, so both sides set
 * it here: the digest is taken at 0, and an unchanged answer gets the new time. */
static void stamp(json_object *observed, int64_t at) {
    json_object *data = f_field(observed, "data"), *tasks = f_field(data, "tasks"); size_t i;
    if (f_field(data, "receiver_observed_at")) f_int_add(data, "receiver_observed_at", at);
    for (i = 0; json_object_is_type(tasks, json_type_array) && i < json_object_array_length(tasks); i++) {
        json_object *times = f_field(json_object_array_get_idx(tasks, i), "observation_timestamps");
        if (f_field(times, "receiver_observed_at")) f_int_add(times, "receiver_observed_at", at);
    }
}
json_object *f_refresh_serve(json_object *request) {
    json_object *data = json_object_new_object(), *observed = task_overview(); const char *text, *known = f_string(request, "known");
    int64_t now = (int64_t)time(NULL); char digest[65]; bool changed;
    json_object_object_add(data, "handshake", f_handshake_brief());
    json_object_object_add(data, "listed", f_listing(true));
    json_object_object_add(data, "observed", observed);
    stamp(observed, 0);
    text = json_object_to_json_string_ext(data, JSON_C_TO_STRING_PLAIN);
    f_sha256_text(text, strlen(text), digest);
    changed = !known || strcmp(known, digest) != 0;
    if (changed) stamp(observed, now);
    else { json_object_put(data); data = json_object_new_object(); }
    f_string_add(data, "digest", digest);
    f_int_add(data, "receiver_observed_at", now);
    json_object_object_add(data, "changed", json_object_new_boolean(changed));
    return f_success("fleet-refresh", data);
}

#define ROW(name) {.key = name, .kind = F_RECORD, .may_lack = true, .fits = f_response_valid, .says = "must be an answer"}
/* Without a digest the host is known to understand the request, and no more. */
static const struct f_shape answer_shape = {.members = (const struct f_member[]){
    {.key = "schema_version", .kind = F_NUMBER, .least = 1, .most = 1}, {.key = "alias", .kind = F_TEXT},
    {.key = "digest", .kind = F_TEXT}, ROW("handshake"), ROW("listed"), ROW("observed"), {.key = NULL}}};
#undef ROW

static const char *const parts[] = {"handshake", "listed", "observed", NULL};

static bool succeeded(json_object *envelope) { return json_object_get_boolean(f_field(envelope, "ok")); }
static json_object *copied(json_object *value) { return f_parse(json_object_to_json_string_ext(value, JSON_C_TO_STRING_PLAIN)); }

/* What an answer that carries everything must hold: a receiver that passes the
 * same judgment as its handshake alone, and two answers. */
static bool whole_answer(const struct f_remote *remote, json_object *data) {
    json_object *handshake; const char *digest = f_string(data, "digest"); bool good; size_t i;
    if (!digest || strlen(digest) != 64) return false;
    for (i = 0; parts[i]; i++) if (!f_response_valid(f_field(data, parts[i]))) return false;
    handshake = f_handshake_judged(remote, copied(f_field(data, "handshake")));
    good = succeeded(handshake) && f_advertises(handshake, "refresh");
    json_object_put(handshake); return good;
}
static void remember(const struct f_remote *remote, json_object *data) {
    json_object *record = json_object_new_object(); size_t i;
    f_string_add(record, "digest", data ? f_string(data, "digest") : "");
    for (i = 0; data && parts[i]; i++) f_copy_field(record, parts[i], data, parts[i]);
    f_standing_save(remote, F_ANSWER, record);
    json_object_put(record);
}
/* The rows to use from an answer: its own, or the kept ones when it says that
 * they still hold. NULL when it says neither. */
static json_object *current_rows(const struct f_remote *remote, json_object *kept, json_object *data) {
    json_object *changed = f_field(data, "changed"); const char *digest = f_string(data, "digest");
    if (!json_object_is_type(changed, json_type_boolean) || !json_object_is_type(f_field(data, "receiver_observed_at"), json_type_int)) return NULL;
    if (json_object_get_boolean(changed)) return whole_answer(remote, data) ? data : NULL;
    if (!digest || !*digest || strcmp(digest, f_string(kept, "digest"))) return NULL;
    return f_field(kept, "handshake") && f_field(kept, "listed") && f_field(kept, "observed") ? kept : NULL;
}
/* The identity of the host is what this session's SSH client logged, on the
 * outer answer; one inside a part would be the receiver's own word. */
static json_object *part(const struct f_remote *remote, json_object *rows, const char *key, const char *action, json_object *answer) {
    json_object *row = json_object_get(f_field(rows, key)), *data = f_field(row, "data");
    const char *peer = f_string(f_field(answer, "data"), "peer_fingerprint");
    if (succeeded(row) && peer) f_string_add(data, "peer_fingerprint", peer);
    return f_observation_judged(remote, action, f_field(rows, "handshake"), row);
}
static void unidentified(json_object *row) {
    json_object *data = f_field(row, "data");
    if (json_object_is_type(data, json_type_object)) json_object_object_del(data, "peer_fingerprint");
}
/* True when the answer settles the question. */
static bool settled(const struct f_remote *remote, json_object *kept, json_object *answer, json_object **listed, json_object **observed) {
    json_object *data = f_field(answer, "data"), *rows; size_t i;
    if (!succeeded(answer)) {
        if (!f_listed(no_answer, f_string(f_field(answer, "error"), "code"))) return false;
        f_string_add(answer, "host", remote->name);
        *listed = copied(answer); *observed = json_object_get(answer);
        return true;
    }
    if (!(rows = current_rows(remote, kept, data))) return false;
    if (rows == data) {
        for (i = 0; parts[i]; i++) unidentified(f_field(data, parts[i]));
        remember(remote, data);
    }
    stamp(f_field(rows, "observed"), json_object_get_int64(f_field(data, "receiver_observed_at")));
    *listed = part(remote, rows, "listed", "list", answer);
    *observed = part(remote, rows, "observed", "overview", answer);
    return true;
}
json_object *f_refresh_ask(const struct f_remote *remote, unsigned seconds, json_object **listed) {
    json_object *kept = f_standing_load(remote, F_ANSWER, &answer_shape), *request, *answer, *observed = NULL; bool refreshes, done, asked = kept != NULL;
    if (asked) {
        request = f_observation_request("refresh");
        if (*f_string(kept, "digest")) f_copy_field(request, "known", kept, "digest");
        answer = f_request_inline(remote, request, seconds);
        done = settled(remote, kept, answer, listed, &observed);
        json_object_put(answer); json_object_put(request); json_object_put(kept);
        if (done) return observed;
        /* As when an older Hydra was installed there. */
        f_standing_drop(remote->name, F_ANSWER);
    }
    observed = f_observe_pair(remote, "list", "overview", seconds, listed, &refreshes);
    if (refreshes && !asked) remember(remote, NULL);
    return observed;
}
