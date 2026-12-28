#include "fleet/plan/plan.h"
#include "fleet/state/records.h"
#include "fleet/steps/steps.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static bool save_answer(const char *run, json_object *answer) {
    char path[F_PATH]; struct hydra_text text = {0}; char *line; bool ok = json_object_get_boolean(f_field(answer, "ok"));
    hydra_text_format(&text, "%s\n", json_object_to_json_string_ext(answer, JSON_C_TO_STRING_PLAIN));
    line = hydra_text_take(&text);
    ok = line && !f_path(path, sizeof(path), run, "plan-verification.json") && !f_write(path, line, strlen(line), true) && ok;
    free(line); json_object_put(answer);
    return ok;
}
static void forget(const char *run) {
    static const char *const names[] = {"verification-plan-sha256", "verified-at"}; char path[F_PATH];
    for (size_t i = 0; i < 2; i++) if (!f_path(path, sizeof(path), run, names[i])) (void)unlink(path);
}
int run_accept(const char *run) {
    char digest[80], *argv[] = {(char *)"finish", (char *)run, NULL};
    if (plan_run_guard(run, false) || !save_answer(run, plan_cli(2, argv))) return 1;
    /* When that was, for the statistics only. The digest comes last, so that a
     * record that was cut off stays unknown. */
    forget(run);
    f_record_copy(run, "plan-accepted", digest, sizeof(digest));
    if (!f_record_put_number(run, "verified-at", (int64_t)time(NULL)) || !f_record_put(run, "verification-plan-sha256", digest)) forget(run);
    return 0;
}
