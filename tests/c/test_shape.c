#define _XOPEN_SOURCE 700
#include "fleet/support/shape.h"
#include "fleet/support/json.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
const char *f_home, *f_hydra;

struct host { char target[16], home[16]; int64_t seats; bool shared; };
static bool absolute(json_object *value) { return *f_text(value) == '/'; }
static const char *const states[] = {"up", "down", NULL};
static const struct f_shape disk = {.closed = true, .members = (const struct f_member[]){
    {.key = "name", .kind = F_TEXT, .least = 1, .most = 4}, {.key = "state", .kind = F_TEXT, .words = states}, {.key = NULL}}};
static const struct f_shape host = {.members = (const struct f_member[]){
    {.key = "schema_version", .kind = F_NUMBER, .least = 1, .most = 1},
    {.key = "target", .kind = F_TEXT, .most = 100, F_AT(struct host, target)},
    {.key = "home", .kind = F_TEXT, .may_lack = true, .fits = absolute, .says = "must be an absolute path", F_AT(struct host, home)},
    {.key = "seats", .kind = F_NUMBER, .may_lack = true, .keep = true, .least = -5, .most = INT64_MAX, F_AT(struct host, seats)},
    {.key = "shared", .kind = F_FLAG, .may_lack = true, F_AT(struct host, shared)},
    {.key = "labels", .kind = F_TEXTS, .may_lack = true, .most = 2, .each = 3},
    {.key = "disks", .kind = F_RECORDS, .may_lack = true, .most = 3, .of = &disk},
    {.key = "extra", .kind = F_RECORD, .may_lack = true}, {.key = NULL}}};

/* Members after a target that fits; expected is the reason, or NULL. */
static void expect(const char *members, const char *expected) {
    char text[512]; struct hydra_text why = {0}; char *reason;
    assert(snprintf(text, sizeof(text), "{\"schema_version\":1,\"target\":\"a\"%s}", members) < (int)sizeof(text));
    json_object *value = f_parse(text); assert(value);
    assert(f_shape_fits(value, &host, &why) == !expected && f_shape_fits(value, &host, NULL) == !expected);
    reason = hydra_text_take(&why); assert(reason);
    if (strcmp(reason, expected ? expected : "")) { fprintf(stderr, "%s\n  got      %s\n  expected %s\n", members, reason, expected ? expected : "none"); abort(); }
    free(reason); json_object_put(value);
}
static void reason_cases(void) {
    expect("", NULL);
    expect(",\"unlisted\":1,\"home\":null,\"disks\":[],\"extra\":{\"x\":1}", NULL);
    expect(",\"home\":\"x\"", "home must be an absolute path");
    expect(",\"home\":4", "home must be text");
    expect(",\"home\":\"/a\\u0000b\"", "home must be text");
    expect(",\"home\":\"/a\\nb\"", "home has a control character");
    expect(",\"home\":\"/234567890123456\"", "home is longer than 15 bytes");
    expect(",\"seats\":1.5", "seats must be a whole number");
    expect(",\"seats\":-6", "seats must be -5 to 9223372036854775807");
    expect(",\"shared\":1", "shared must be true or false");
    expect(",\"labels\":[\"abc\",\"abcd\"]", "labels[1] is longer than 3 bytes");
    expect(",\"labels\":[\"a\",\"b\",\"c\"]", "labels must have this many items: 0 to 2");
    expect(",\"labels\":{}", "labels must be a list");
    expect(",\"extra\":[]", "extra must be an object");
    expect(",\"disks\":[{\"name\":\"a\",\"state\":\"up\"},{\"name\":\"\",\"state\":\"up\"}]", "disks[1].name is empty");
    expect(",\"disks\":[{\"name\":\"a\",\"state\":\"off\"}]", "disks[0].state is not one of the known values");
    expect(",\"disks\":[{\"name\":\"a\"}]", "disks[0].state is missing");
    expect(",\"disks\":[{\"name\":\"a\",\"state\":\"up\",\"size\":1}]", "disks[0].size is not known here");
    expect(",\"disks\":[7]", "disks[0] must be an object");
}
static void whole_cases(void) {
    struct hydra_text why = {0}; char *reason; json_object *old = f_parse("{\"schema_version\":2,\"target\":\"a\"}");
    assert(!f_shape_fits(NULL, &host, &why)); reason = hydra_text_take(&why);
    assert(!strcmp(reason, "the record must be an object")); free(reason);
    assert(!f_shape_fits(old, &host, &why)); reason = hydra_text_take(&why);
    assert(!strcmp(reason, "schema_version must be 1")); free(reason); json_object_put(old);
}
static void field_cases(void) {
    struct host before = {.target = "b", .seats = -3, .shared = true}, after;
    json_object *value = f_shape_write(&before, &host);
    assert(!strcmp(json_object_to_json_string_ext(value, JSON_C_TO_STRING_PLAIN), "{\"schema_version\":1,\"target\":\"b\",\"seats\":-3,\"shared\":true}"));
    memset(&after, 'x', sizeof(after));
    assert(f_shape_read(value, &host, &after, NULL));
    assert(!strcmp(after.target, "b") && !after.home[0] && after.seats == -3 && after.shared);
    json_object_put(value);
    memset(&before, 0, sizeof(before));
    value = f_shape_write(&before, &host);
    assert(!strcmp(json_object_to_json_string_ext(value, JSON_C_TO_STRING_PLAIN), "{\"schema_version\":1,\"target\":\"\",\"seats\":0}"));
    /* The member allows 100 bytes and the field holds 15: refused, not cut,
     * and the struct stays as it was. */
    f_string_add(value, "target", "1234567890123456");
    assert(f_shape_fits(value, &host, NULL) && !f_shape_read(value, &host, &after, NULL) && !strcmp(after.target, "b"));
    f_string_add(value, "target", "123456789012345");
    assert(f_shape_read(value, &host, &after, NULL) && !strcmp(after.target, "123456789012345"));
    json_object_put(value);
}
int main(void) {
    reason_cases(); whole_cases(); field_cases();
    puts("shape: ok");
    return 0;
}
