#ifndef HYDRA_FLEET_LIST_H
#define HYDRA_FLEET_LIST_H
#include "fleet/state/heads.h"
#include "fleet/state/lifecycle.h"
#include "fleet/state/sessions.h"
#include <time.h>

/* hydra list and hydra status: the active heads of the project, read once.
 * They change nothing except the saved states of pull requests. */

/* One head. A text that the record lacks is "-". */
struct list_row {
    const char *branch;
    char *session, *profile, *group, *created, *dependencies, *pull;
    long long age;         /* seconds; 0 when created is not a time */
    char *duration;        /* "5m", "2h 3m"; "" when created is "-" */
    bool headless, active, current;
    struct f_lifecycle state;
    /* Filled by list_facts. */
    char *pull_state;      /* OPEN, DRAFT, MERGED, CLOSED or UNKNOWN; NULL when not asked */
    char *base_ref;        /* NULL when Git cannot compare the head */
    long long ahead, behind, dirty;
};
struct list_heads { struct f_heads heads; struct f_sessions sessions; struct list_row *rows; size_t count; bool any; /* also of other groups */ };

/* No rows outside a project. False only without memory. group may be NULL for
 * every head. Free with list_free in every case. */
HYDRA_MUST_USE bool list_load(struct list_heads *list, const char *group);
void list_free(struct list_heads *list);

/* Asks Git and GitHub about all rows at once. */
struct list_wants { bool git, pulls, refresh; };
void list_facts(struct list_heads *list, struct list_wants wants);

int list_command(int argc, char **argv);
int status_command(int argc, char **argv);
int lifecycle_command(int argc, char **argv);
int wait_command(int argc, char **argv);
/* An age in its two largest units, to free; "-" for a time still to come. */
char *list_duration(long long age);
/* What the head waits for as JSON, or null. */
void list_print_waiting(const struct f_lifecycle *state);
int group_status_command(int argc, char **argv);
/* The members of a row's JSON that list and status share, in two parts. */
void list_print_identity(const struct list_row *row);
void list_print_state(const struct list_row *row);
/* (5m) [ai: claude], of what is known. */
void list_print_age_and_agent(const struct list_row *row);
/* [declared: ...] [observed: ...] [live: ...] [waiting: ...] */
void list_print_lifecycle(const struct list_row *row);
void list_print_table(const struct list_heads *list, bool git);
#endif
