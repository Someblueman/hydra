#include "fleet/centre/centre.h"
#include "fleet/attention_tui.h"
#include "fleet/cli.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/workflow/workflow_attention.h"
#include <string.h>

int attention_print(bool json) {
    char project[64]; json_object *local; struct f_attention all = {0}; int status = 0;
    if (!f_project_id(project)) return json ? f_refuse(true, "workflow attention", "not_initialized", "Hydra project identity is unavailable", "run hydra init") : 1;
    local = wd_attention(project);
    if (json || !json_object_get_boolean(f_field(local, "ok"))) status = f_emit(local);
    else if (!f_attention_add(&all, local) || !f_attention_print(&all)) status = 1;
    hydra_text_free(&all.rows); json_object_put(local);
    return status;
}
size_t remotes_count(void) {
    char directory[F_PATH]; struct f_names names = {0}; size_t count = 0;
    if (!f_path(directory, sizeof(directory), f_home, "fleet/remotes") && f_names_load(&names, directory, ""))
        for (size_t i = 0; i < names.count; i++) {
            size_t length = strlen(names.names[i]);
            if (length > 5 && !strcmp(names.names[i] + length - 5, ".json") && f_record_file(directory, names.names[i])) count++;
        }
    f_names_free(&names);
    return count;
}
/* A side that fails adds nothing, and the rows are then marked as partial. */
int attention_all_print(void) {
    char project[64]; struct f_attention all = {0}; json_object *local = f_project_id(project) ? wd_attention(project) : NULL, *remote = remotes_count() ? f_attention_remote() : NULL;
    bool here = f_attention_add(&all, local), there = remote && f_attention_add(&all, remote), shown;
    if (!here || (remote && !there)) all.partial = true;
    shown = (here || there) && f_attention_print(&all);
    hydra_text_free(&all.rows); json_object_put(local); json_object_put(remote);
    return shown ? 0 : 1;
}
