#ifndef HYDRA_FLEET_REPLY_H
#define HYDRA_FLEET_REPLY_H
#include <json-c/json.h>
#include <stdbool.h>

/* The arguments of `fleet reply`: a branch and options of `hydra reply`. An
 * answer must name its wait, since the caller saw the question a while ago; a
 * call without an answer only reads. */
#define F_REPLY_USAGE "a reply takes a branch, and an answer names its --wait ID (--stdin is local only)"
struct f_reply { bool valid, answers; };
struct f_reply f_reply_read(json_object *args);
#endif
