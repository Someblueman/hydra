#ifndef HYDRA_FLEET_TRANSPORT_STANDING_H
#define HYDRA_FLEET_TRANSPORT_STANDING_H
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
#endif
