#ifndef HYDRA_FLEET_TRANSPORT_STANDING_H
#define HYDRA_FLEET_TRANSPORT_STANDING_H
#include "fleet/support/shape.h"
#include "fleet/transport/remote.h"

/* How the control centre asks its hosts. It asks every two seconds, so one
 * host that is off or slow must not hold up the rows of the others. How a
 * host last did is kept in fleet/standing/NAME.json; a host in good standing
 * is asked and waited for, and has no such record. One that did not answer,
 * or took long to, is asked by a process that nobody waits for, while its last
 * answer or failure is shown. The commands a person types, such as
 * `fleet list`, always ask. */

/* The listing and the overview of one host as {"listed":ROW,"observed":ROW,
 * "confirmed_at":SECONDS}, each ROW as f_observe_pair returns it. "due" is
 * true when the rows are the recorded ones and the host is to be asked again
 * with f_standing_ask_later. now asks and waits whatever the record says. */
json_object *f_standing_rows(const struct f_remote *remote, unsigned seconds, bool now);
/* Asks these hosts, an array of names, in a process of its own that records
 * what they answer. It ends within the time one host has to answer. */
void f_standing_ask_later(json_object *names, unsigned seconds);
/* Forgets how a host did, for an alias that is replaced or removed. */
void f_standing_forget(const char *name);

/* One private file of a host in fleet/standing, NAME and a suffix. */
/* The last answer of a host that can say "unchanged" (transport/refresh.h). */
#define F_ANSWER ".answer"
/* The record when it fits, was written by f_standing_save, and is for the same
 * destination under this name; else NULL. */
json_object *f_standing_load(const struct f_remote *remote, const char *suffix, const struct f_shape *shape);
/* Adds schema_version and alias to record, which stays the caller's. */
void f_standing_save(const struct f_remote *remote, const char *suffix, json_object *record);
void f_standing_drop(const char *name, const char *suffix);
#endif
