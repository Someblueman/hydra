#include "fleet/attention_tui.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <stdio.h>
#include <string.h>

#define ATTENTION_LIMIT 512U
#define ATTENTION_MAX_FIELD 127U
#define ATTENTION_HASH 65U
#define ATTENTION_DETAIL 256U

const char *f_text_or_dash(json_object *object, const char *key)
{
    const char *text = f_string(object, key);
    return text && *text ? text : "-";
}
static const char *item_binding(json_object *item)
{
    const char *binding = f_string(item, "binding");
    if (!binding || !*binding) binding = f_string(item, "spec_sha256");
    return binding && *binding ? binding : "-";
}
static bool bounded(const char *text, size_t maximum)
{
    const unsigned char *cursor = (const unsigned char *)(text ? text : "");
    size_t length = strlen((const char *)cursor);
    if (!length || length > maximum || strchr((const char *)cursor, '\t')) return false;
    for (; *cursor; cursor++) if (*cursor < 0x20U || *cursor == 0x7fU) return false;
    return true;
}
static bool one_of(const char *text, const char *const choices[], size_t count)
{
    size_t i;
    for (i = 0U; i < count; i++) if (!strcmp(text, choices[i])) return true;
    return false;
}
static bool valid_route(json_object *route)
{
    static const char *const routes[] = {"workflow-request", "workflow-evidence", "task-observe", "task-result", "agent-record", "unavailable"};
    return json_object_is_type(route, json_type_object) &&
        bounded(f_text_or_dash(route, "kind"), ATTENTION_MAX_FIELD) &&
        one_of(f_text_or_dash(route, "kind"), routes, 6U) &&
        json_object_is_type(f_field(route, "navigable"), json_type_boolean);
}
static bool valid_item(json_object *item)
{
    static const char *const freshness[] = {"fresh", "stale", "unknown", "expired"};
    static const char *const kinds[] = {"approval", "result", "permission", "unknown", "approval_expired", "failure"};
    const char *fields[] = {f_text_or_dash(item, "source"), f_text_or_dash(item, "kind"), f_text_or_dash(item, "reason"), f_text_or_dash(item, "project_id"), f_text_or_dash(item, "host"), f_text_or_dash(item, "task_id"), f_text_or_dash(item, "run_id"), f_text_or_dash(item, "step_id"), f_text_or_dash(item, "attempt_id"), f_text_or_dash(item, "head_id"), f_text_or_dash(item, "current_instance"), f_text_or_dash(item, "request_id"), item_binding(item)};
    json_object *route = f_field(item, "route");
    size_t i;
    for (i = 0U; i < 13U; i++) {
        size_t maximum = i == 2U ? 255U : i == 12U ? 64U : ATTENTION_MAX_FIELD;
        if (!bounded(fields[i], maximum)) return false;
    }
    if (!bounded(f_text_or_dash(item, "revision"), F_LIMIT) || !bounded(f_text_or_dash(item, "freshness"), 32U)) return false;
    return one_of(f_text_or_dash(item, "freshness"), freshness, 4U) && one_of(f_text_or_dash(item, "kind"), kinds, 6U) && valid_route(route);
}
static void identity_text(json_object *item, char *output, size_t capacity)
{
    (void)snprintf(output, capacity, "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s", f_text_or_dash(item, "source"), f_text_or_dash(item, "kind"), f_text_or_dash(item, "project_id"), f_text_or_dash(item, "host"), f_text_or_dash(item, "task_id"), f_text_or_dash(item, "run_id"), f_text_or_dash(item, "step_id"), f_text_or_dash(item, "attempt_id"), f_text_or_dash(item, "head_id"), f_text_or_dash(item, "current_instance"), f_text_or_dash(item, "request_id"), item_binding(item));
}
/* The revision and identity hashes are SHA-256 digests of the revision text
 * and of the tab-separated identity fields. */
static void item_hashes(json_object *item, char revision[ATTENTION_HASH], char identity[ATTENTION_HASH])
{
    char text[4096];
    const char *recorded = f_text_or_dash(item, "revision");
    identity_text(item, text, sizeof(text));
    f_sha256_text(recorded, strlen(recorded), revision);
    f_sha256_text(text, strlen(text), identity);
}
static bool valid_items(json_object *array, json_object **items, size_t *count)
{
    size_t i, length = json_object_array_length(array);
    if (length > ATTENTION_LIMIT) return false;
    for (i = 0U; i < length; i++) {
        items[*count] = json_object_array_get_idx(array, i);
        if (!json_object_is_type(items[*count], json_type_object) || !valid_item(items[*count])) return false;
        (*count)++;
    }
    return true;
}
int f_attention_item_hashes(json_object *item, char revision[65], char identity[65])
{
    if (!valid_item(item)) return 1;
    item_hashes(item, revision, identity);
    return 0;
}
/* Version 2 appended one presentation label (the workflow or task name). It is
 * never part of the identity or revision; an unusable label is sent as "-". */
static const char *item_label(json_object *item)
{
    const char *label = f_string(item, "label");
    return label && bounded(label, ATTENTION_MAX_FIELD) ? label : "-";
}
/* Version 3 appends one presentation detail: the requirement IDs a failed
 * check decides, comma separated and bounded, the start of the question a
 * request asks, or "-". Like the label it is
 * outside the identity and the revision hash. */
static bool detail_append(char detail[ATTENTION_DETAIL], size_t *used, const char *id)
{
    size_t length = id ? strlen(id) : 0U;
    if (!length || !bounded(id, ATTENTION_MAX_FIELD)) return true;
    if (*used + length + 2U >= ATTENTION_DETAIL) return false;
    *used += (size_t)snprintf(detail + *used, ATTENTION_DETAIL - *used, "%s%s", *used ? ", " : "", id);
    return true;
}
/* As much of the question as fits, cut between characters. */
static bool question_detail(const char *question, char detail[ATTENTION_DETAIL])
{
    size_t length = question ? strlen(question) : 0U;
    if (!length || !bounded(question, F_LIMIT)) return false;
    if (length >= ATTENTION_DETAIL) {
        length = ATTENTION_DETAIL - 4U;
        while (length && ((unsigned char)question[length] & 0xC0U) == 0x80U) length--;
        (void)snprintf(detail, ATTENTION_DETAIL, "%.*s...", (int)length, question);
    } else (void)snprintf(detail, ATTENTION_DETAIL, "%s", question);
    return true;
}
static void item_detail(json_object *item, char detail[ATTENTION_DETAIL])
{
    json_object *requirements = f_field(item, "requirements");
    size_t i, used = 0U, count = json_object_is_type(requirements, json_type_array) ? json_object_array_length(requirements) : 0U;
    detail[0] = '\0';
    if (question_detail(f_string(item, "question"), detail)) return;
    for (i = 0U; i < count; i++)
        if (!detail_append(detail, &used, json_object_get_string(json_object_array_get_idx(requirements, i)))) break;
    if (!used) (void)snprintf(detail, ATTENTION_DETAIL, "-");
}
static void output_item(json_object *item, const char *revision, const char *identity)
{
    char detail[ATTENTION_DETAIL];
    json_object *route = f_field(item, "route");
    printf("ITEM\t"); fputs(f_text_or_dash(item, "source"), stdout); printf("\t"); fputs(f_text_or_dash(item, "kind"), stdout); printf("\t"); fputs(f_text_or_dash(item, "reason"), stdout); printf("\t"); fputs(f_text_or_dash(item, "project_id"), stdout); printf("\t"); fputs(f_text_or_dash(item, "host"), stdout); printf("\t"); fputs(f_text_or_dash(item, "task_id"), stdout); printf("\t"); fputs(f_text_or_dash(item, "run_id"), stdout); printf("\t"); fputs(f_text_or_dash(item, "step_id"), stdout); printf("\t"); fputs(f_text_or_dash(item, "attempt_id"), stdout); printf("\t"); fputs(f_text_or_dash(item, "head_id"), stdout); printf("\t"); fputs(f_text_or_dash(item, "current_instance"), stdout); printf("\t"); fputs(f_text_or_dash(item, "request_id"), stdout); printf("\t"); fputs(item_binding(item), stdout); printf("\t%s\t%s\t", revision, identity); fputs(f_text_or_dash(item, "freshness"), stdout); printf("\t"); fputs(f_text_or_dash(route, "kind"), stdout); printf("\t%d\t", json_object_get_boolean(f_field(route, "navigable")) ? 1 : 0); fputs(item_label(item), stdout); item_detail(item, detail); printf("\t%s\n", detail);
}
int f_attention_tui_data(json_object *aggregate)
{
    json_object *data = f_field(aggregate, "data");
    json_object *array = f_field(data, "items");
    json_object *partial_value = f_field(data, "partial");
    json_object *truncated_value = f_field(data, "truncated");
    json_object *items[ATTENTION_LIMIT];
    char revision[ATTENTION_HASH], identity[ATTENTION_HASH];
    size_t count = 0U, i;
    bool partial, truncated;
    if (!json_object_is_type(array, json_type_array) ||
        !json_object_is_type(partial_value, json_type_boolean) ||
        !json_object_is_type(truncated_value, json_type_boolean) ||
        !valid_items(array, items, &count)) return 1;
    truncated = json_object_get_boolean(truncated_value);
    partial = json_object_get_boolean(partial_value) || truncated;
    puts("HYDRA_ATTENTION\t3");
    for (i = 0U; i < count; i++) {
        item_hashes(items[i], revision, identity);
        output_item(items[i], revision, identity);
    }
    printf("END\t%zu\t%d\t%d\n", count, partial ? 1 : 0, truncated ? 1 : 0);
    return ferror(stdout) ? 1 : 0;
}
