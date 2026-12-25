#ifndef HYDRA_FLEET_H
#define HYDRA_FLEET_H
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <stdbool.h>
#include <stddef.h>
#include <signal.h>
#include <stdio.h>
#define F_LIMIT (8U * 1024U * 1024U)
#define F_PATH 4096
#define F_PROTOCOL 1
#define F_VERSION "5.0.1"
/* Process configuration is initialized by main before dispatch. */
extern const char *f_home, *f_hydra;
/* Where projects are recorded: HYDRA_STATE_V2_ROOT, or state/v2 in f_home. */
const char *f_state_root(void);
struct json_object;
/* Caller owns the returned JSON; this projection is read-only. */
struct json_object *f_attention_aggregate(struct json_object *aggregate);
#endif
