#ifndef HYDRA_FLEET_STATE_STAGE_H
#define HYDRA_FLEET_STATE_STAGE_H
#include "fleet/fleet.h"
#include "hydra_text.h"
#include <time.h>

/* A record is made under a hidden name and then gets its own, so nobody reads
 * half of one. Its files are not synced one by one, as f_record_put does: there
 * can be dozens. failed is looked at once, when it is published. */
struct f_stage { char path[F_PATH]; bool failed; };
struct f_stage f_stage_open(const char *directory, const char *kind);
/* A one-line value. */
void f_stage_put(struct f_stage *stage, const char *name, const char *value);
void f_stage_put_time(struct f_stage *stage, const char *name, time_t when);
/* A file of the two texts. */
void f_stage_put_text(struct f_stage *stage, const char *name, const char *value, const char *end);
/* Gives it its name, or removes it. */
HYDRA_MUST_USE bool f_stage_publish(struct f_stage *stage, const char *path);
#endif
