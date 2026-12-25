#ifndef HYDRA_NATIVE_PLAN_FIXTURE_H
#define HYDRA_NATIVE_PLAN_FIXTURE_H
#include "support.h"
/* Shared by the plan inspection and evaluation tests: the fixture plan in a
 * repository of its own, compiled through the public command, with estimates
 * written for it. pf_setup leaves the test in that repository. */
extern char pf_folder[F_PATH], pf_hydra[F_PATH], pf_estimates[F_PATH],
    pf_origin[F_PATH];
extern json_object *pf_plan;
void pf_setup(void);
void pf_finish(const char *message);
json_object *pf_cli(const char *op, const char *a, const char *b, const char *c,
                    const char *d, int status);
/* The data of an envelope, which is released. */
json_object *pf_data(json_object *v);
/* Compiles p, or the fixture plan when it is NULL. */
void pf_compile(const char *name, json_object *p, char output[F_PATH],
                char digest[65]);
void pf_range(json_object *row, int low, int high);
void pf_write_estimates(const char *a, int low, int high, const char *b,
                        int blow, int bhigh);
#endif
