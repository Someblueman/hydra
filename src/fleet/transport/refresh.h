#ifndef HYDRA_FLEET_TRANSPORT_REFRESH_H
#define HYDRA_FLEET_TRANSPORT_REFRESH_H
#include "fleet/transport/remote.h"

/* What the control centre asks each host every two seconds. The request
 * "refresh" is answered with the listing and the overview together, or, when
 * the requester names the digest of the answer it has and nothing is different,
 * with "unchanged" alone. The receiver keeps nothing between two requests: it
 * works the whole answer out each time, so unchanged never means "not looked".
 * A receiver that does not advertise it is asked as before. */

/* The receiver's half. The request is borrowed. */
json_object *f_refresh_serve(json_object *request);
/* The listing (*listed) and the overview (returned) of a host, each as
 * f_observe_pair gives it, by whichever way the host understands. */
json_object *f_refresh_ask(const struct f_remote *remote, unsigned seconds, json_object **listed);
#endif
