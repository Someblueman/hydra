#ifndef HYDRA_FLEET_AWAY_H
#define HYDRA_FLEET_AWAY_H
#include "fleet/fleet.h"
#include <json-c/json.h>

/* A plan that another computer does. The plan runs there as an ordinary plan
 * run, from the exact commit it was approved for, in the host's own checkout
 * of the project. Here a run with one away step sends the commits the host
 * lacks, follows the plan there and brings back the commit its checks passed
 * on. The host needs the project and Hydra with the capability plan-away. */
#define AWAY_CAPABILITY "plan-away"
#define AWAY_COMMAND "hydra-plan-away"
/* A plan's host: a registered alias, or this word for whichever is free. */
#define AWAY_ANY "any"
/* The last commit the host's checks passed on, under the plan's digest. */
#define AWAY_REFS "refs/hydra/away/"
#define AWAY_CHUNK (1024U * 1024U)

/* Inputs are borrowed; returned JSON belongs to the caller. */
/* The length of an array; 0 for anything else a host may have sent. */
size_t away_length(json_object *array);
/* The host a compiled plan or a plan names, or NULL when it runs here. */
const char *away_host(json_object *plan);
/* Whether text can stand in a plan as its host. */
bool away_host_name(const char *text);
/* What keeps a plan on this computer, or NULL. */
const char *away_bound(json_object *plan);
/* Receiver: one request of the action "away". */
json_object *away_serve(json_object *request);
/* One request to a host: args gets op added. The host's answer. */
json_object *away_request(const char *host, const char *op, json_object *args, unsigned seconds);
/* The root commits of the project at source, by which a host knows it. */
json_object *away_roots(const char *source);
/* away-hosts, away-place, away-plan, away-run and plan-host of hydra-fleet
 * workflow-plan. */
json_object *away_hosts_cli(int argc, char **argv);
json_object *away_place_cli(int argc, char **argv);
json_object *away_plan_cli(int argc, char **argv);
json_object *away_run_cli(int argc, char **argv);
json_object *away_wish_cli(int argc, char **argv);
json_object *away_rebind_cli(int argc, char **argv);
#endif
