#include "fleet/workflow/workflow_usage.h"
#include "fleet/plan/plan.h"
#include "fleet/review_result.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <dirent.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define WU_FIELD 79U

/* Statistics rows are tab separated: every text value is single-line,
 * printable and bounded, and absent evidence is "-" rather than zero. */
void wu_text(struct hydra_text *out, const char *value)
{
    char field[WU_FIELD + 1];
    size_t i;
    for (i = 0; value && value[i] && i < WU_FIELD; i++)
        field[i] = (unsigned char)value[i] < 32U || value[i] == 127 ? '?' : value[i];
    field[i] = '\0';
    hydra_text_add(out, "\t");
    hydra_text_add(out, i ? field : "-");
}

void wu_count(struct hydra_text *out, json_object *agent, const char *key)
{
    json_object *value = f_field(agent, key);
    if (json_object_is_type(value, json_type_int) && json_object_get_int64(value) >= 0)
        hydra_text_format(out, "\t%lld", (long long)json_object_get_int64(value));
    else
        hydra_text_add(out, "\t-");
}

void wu_cost(struct hydra_text *out, json_object *agent)
{
    json_object *value = f_field(agent, "cost_usd");
    double usd = value ? json_object_get_double(value) : -1.0;
    if (value && isfinite(usd) && usd >= 0 && usd < 1e9)
        hydra_text_format(out, "\t%lld", (long long)llround(usd * 1e6));
    else
        hydra_text_add(out, "\t-");
}

int wu_print(struct hydra_text *rows)
{
    char *text = hydra_text_take(rows);
    if (!text)
        return 1;
    fputs(text, stdout);
    free(text);
    return ferror(stdout) ? 1 : 0;
}

static bool project_of(const char *run, char project[F_PATH])
{
    char *marker;
    if (f_copy(project, F_PATH, run) || !(marker = strstr(project, "/workflows/runs/")))
        return false;
    *marker = 0;
    return true;
}

static void step_usage(struct hydra_text *out, const char *run, const char *project, const char *step)
{
    char attempt[F_PATH], log[F_PATH];
    json_object *agent;
    if (plan_attempt_directory(run, step, attempt) || !(agent = review_attempt_agent(project, attempt, log)))
        return;
    hydra_text_add(out, "usage");
    wu_text(out, step);
    wu_text(out, f_string(agent, "profile"));
    wu_text(out, f_string(agent, "executable_version"));
    wu_text(out, f_string(agent, "model"));
    wu_text(out, f_string(agent, "effort"));
    wu_count(out, agent, "tokens_in");
    wu_count(out, agent, "tokens_cached");
    wu_count(out, agent, "tokens_out");
    wu_cost(out, agent);
    hydra_text_add(out, "\n");
    json_object_put(agent);
}

bool wu_usage_rows(const char *run, struct hydra_text *out)
{
    char project[F_PATH], steps[F_PATH];
    DIR *dir;
    struct dirent *entry;
    if (!project_of(run, project) || f_path(steps, sizeof(steps), run, "steps") || !(dir = opendir(steps)))
        return false;
    /* Every step: the reader keeps the ones in its own sample. */
    while ((entry = readdir(dir)))
        if (plan_id(entry->d_name))
            step_usage(out, run, project, entry->d_name);
    closedir(dir);
    return true;
}
