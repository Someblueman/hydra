#ifndef HYDRA_FLEET_SUPPORT_PARALLEL_H
#define HYDRA_FLEET_SUPPORT_PARALLEL_H
#include "fleet/fleet.h"
#include <json-c/json.h>

/* The one way to do several slow things at once, such as asking every host.
 *
 * Runs make(context, item) for item 0 to count - 1, each in a process of its
 * own and at most at_once (F_PARALLEL at most) at a time, so the whole takes
 * as long as the slowest and not as long as all together. What make changes in
 * memory is lost; what it returns is sent back.
 *
 * Returns a new array of count results in the order of the items. A result is
 * NULL when its process failed, returned NULL or more than limit bytes, or
 * could not be started. After a stop request (f_stopped) the processes still
 * running are told to stop, and theirs and all later results are NULL. */
#define F_PARALLEL 16U
typedef json_object *(*f_parallel_make)(void *context, size_t item);
json_object *f_parallel(size_t count, unsigned at_once, size_t limit, f_parallel_make make, void *context);
#endif
