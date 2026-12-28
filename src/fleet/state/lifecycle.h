#ifndef HYDRA_FLEET_STATE_LIFECYCLE_H
#define HYDRA_FLEET_STATE_LIFECYCLE_H
#include "fleet/state/heads.h"
#include "fleet/state/sessions.h"

/* What a head's agent waits for, as its record says (waiting/waiting.h). kind is
 * "permission", "question", "turn" or "" for nothing; reply is how
 * `hydra reply` can answer it. */
struct f_waiting { const char *kind, *reply; char *since, *key, *detail; };
/* The state of a head's current instance. instance is "" when the record has
 * none; the other fields then say "unavailable". */
struct f_lifecycle {
    char *instance, *outcome, *observed, *confidence;
    const char *liveness; /* live, stopped or unavailable */
    struct f_waiting waiting;
    bool complete;        /* meets the head's completion policy */
};
/* head may be NULL. False only without memory; free it in every case. */
HYDRA_MUST_USE bool f_lifecycle_load(struct f_lifecycle *state, const struct f_head *head, const struct f_sessions *sessions);
/* Looks at one wait of a live head instead of the first: by its time and key. False when it
 * is not open. */
HYDRA_MUST_USE bool f_lifecycle_wait(struct f_lifecycle *state, const struct f_head *head, const char *since, const char *key);
void f_lifecycle_free(struct f_lifecycle *state);
/* Whether a dependency's condition holds: complete, outcome=X, observed=X or
 * liveness=X; outcome=terminal is any declared outcome. */
bool f_lifecycle_meets(const struct f_lifecycle *state, const char *condition);
/* Whether it is a condition at all. */
bool f_lifecycle_condition(const char *condition);
#endif
