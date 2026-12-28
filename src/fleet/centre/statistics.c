#include "fleet/centre/centre.h"
#include "fleet/sessions/sessions.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/workflow/workflow_statistics.h"
#include "hydra_statistics.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* The feed: the runs, then the sessions of the heads, and last how many of
 * each. Its schema is in docs/CONTRACTS.md. To free, or NULL. */
static char *feed(void) {
    struct hydra_text text = {0}; char project[64], runs[F_PATH], *rows = NULL; size_t count = 0, steps = 0, sessions = 0; int64_t now = (int64_t)time(NULL); bool good = true;
    hydra_text_format(&text, "HYDRA_STATISTICS\t7\t%lld\n", (long long)now);
    if (!f_project_id(project) || f_format(runs, sizeof(runs), "%s/projects/%s/workflows/runs", f_state_root(), project)) {
        hydra_text_add(&text, "X\tProject identity unavailable\nZ\t0\t0\t0\n");
        return hydra_text_take(&text);
    }
    good = ws_statistics_rows(runs, &text, &count, &steps) && (rows = session_rows(project, now, &sessions));
    if (good) { hydra_text_add(&text, rows); free(rows); hydra_text_format(&text, "Z\t%zu\t%zu\t%zu\n", count, steps, sessions); return hydra_text_take(&text); }
    hydra_text_free(&text);
    return NULL;
}
int statistics_print(void) {
    char *text = feed(); int status = !text || fputs(text, stdout) == EOF;
    free(text);
    return status;
}
int statistics_json_print(void) {
    char *text = feed(); FILE *file = text ? tmpfile() : NULL; struct hs_model *model = calloc(1, sizeof(*model)); struct hs_filter all = {0}; bool good;
    good = file && model && fputs(text, file) != EOF && !fflush(file) && !fseek(file, 0, SEEK_SET) && hs_load(file, model) && hs_write_metrics_json(stdout, model, &all) && putchar('\n') != EOF;
    if (file) (void)fclose(file);
    free(text); free(model);
    if (!good) fputs("Error: the statistics could not be exported\n", stderr);
    return good ? 0 : 1;
}
int statistics_compare(int argc, char **argv) {
    bool plain = argc == 4 && !strcmp(argv[2], "--format") && !strcmp(argv[3], "text");
    if (argc != 2 && !plain && (argc != 4 || strcmp(argv[2], "--format") || strcmp(argv[3], "json"))) return 2;
    return hs_statistics_cli_compare(argv[0], argv[1], plain, stdout, stderr);
}
