#ifndef HYDRA_FLEET_MESSAGES_H
#define HYDRA_FLEET_MESSAGES_H
#include "fleet/fleet.h"
#include "fleet/state/heads.h"

/* The message queue of a head: files in messages/{queue,metadata,receipts,
 * archive} of its record, one name per message in each. */
#define MESSAGE_ID 256
struct message_draft { const char *target, *text, *sender, *type, *delivery; };
/* NULL with the new id in id, or why the message was not queued. */
const char *message_send(const struct message_draft *draft, char id[MESSAGE_ID]);

struct message { char id[MESSAGE_ID], *sender, *type, *delivery, *instance, *text; long long sent_at; bool described; };
/* Is given each message; false stops and leaves this one queued. */
typedef bool (*message_reader)(void *context, const struct message *message);
/* Gives every queued message to reader, oldest first, and takes those it
 * accepted unless peek. One for a replaced instance is marked stale. NULL, or
 * what went wrong. */
const char *message_receive(const char *branch, bool peek, message_reader reader, void *context);
/* Adds the safe-point messages for exactly this instance, of at most budget
 * bytes together, and takes them. */
const char *message_safe_point(const char *branch, const char *instance, size_t budget, struct hydra_text *out);
/* Archives what is queued for a head that ends. */
const char *message_archive(const char *branch);
/* hydra send, hydra recv, and what the shell asks for itself. */
int messages_cli(int argc, char **argv);
#endif
