#ifndef HYDRA_FLEET_ATTENTION_TUI_H
#define HYDRA_FLEET_ATTENTION_TUI_H
#include "hydra_text.h"
#include <json-c/json.h>
#include <stddef.h>
/* The member's text, or "-" when it is absent or empty. */
const char *f_text_or_dash(json_object *object, const char *key);
/* The items of Inbox as rows (HYDRA_ATTENTION 3 in docs/CONTRACTS.md), from one
 * answer or several. */
struct f_attention { struct hydra_text rows; size_t count; bool partial, truncated; };
/* Adds the items of an answer; false, and nothing is added, for one that is no
 * list of valid items. */
HYDRA_MUST_USE bool f_attention_add(struct f_attention *all, json_object *aggregate);
HYDRA_MUST_USE bool f_attention_print(struct f_attention *all);
/* Borrowed validated attention item; caller-owned SHA256 buffers. Uses the
 * same canonical tuple and revision bytes as attention-data fields 15/16. */
int f_attention_item_hashes(json_object *item, char revision[65], char identity[65]);
#endif
