#ifndef HYDRA_TUI_PLAN_DRAFT_H
#define HYDRA_TUI_PLAN_DRAFT_H
#include <stdbool.h>
#include <stddef.h>

/* A readable account of a draft plan that Hydra has not validated yet, read
 * from the JSON the agent published: the workflow schema or the simple form.
 * It says what each step does in words (the branch a spawn creates, the
 * command a step runs, the worker's instructions), what it needs, and the
 * declared limits.
 * Text that does not fit ends in how much is missing ("[... 90 more bytes]").
 * Nothing here is checked; validation still decides what may run. */
#define PLAN_DRAFT_STEPS 64
struct plan_draft_step {
    char id[65], kind[32], role[32], what[1024];
    char needs[PLAN_DRAFT_STEPS * 65U]; /* comma list of step ids, room for every step */
    char agent[65], head[128];          /* the profile, and the branch it works on */
    bool command, check;
};
struct plan_draft {
    size_t step_count, steps_total;
    unsigned heads, minutes, parallelism;
    char tools[512], writes[1024], worker[128], host[128]; /* host: "" for this computer */
    struct plan_draft_step steps[PLAN_DRAFT_STEPS];
};

/* False when text is not one JSON object with a steps array. */
bool plan_draft_parse(const char *text, size_t length, struct plan_draft *out);
#endif
