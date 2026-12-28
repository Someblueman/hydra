#define _XOPEN_SOURCE 700
#include "fleet/launch/launch.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/process.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

bool plan_head_find(struct plan_head *head, const char *branch) {
    char instances[F_PATH];
    *head = (struct plan_head){0};
    if (!f_head_of_branch(branch, &head->head)) { *head->head.id = '\0'; return false; }
    f_record_copy(head->head.directory, "current-instance", head->instance, sizeof(head->instance));
    return f_id(head->instance) && !f_path(instances, sizeof(instances), head->head.directory, "instances") && f_record_directory(instances, head->instance) &&
        !f_path(head->planning, sizeof(head->planning), head->head.directory, "planning");
}
bool plan_head_load(struct plan_head *head, const char *branch) {
    if (plan_head_find(head, branch)) return true;
    if (!*head->head.id) fprintf(stderr, "Error: no Hydra head for branch '%s'\n", branch);
    else fprintf(stderr, "Error: head '%s' has no valid current instance\n", branch);
    return false;
}
bool plan_head_returned(const char *planning) {
    char draft[F_PATH], digest[65];
    return f_record_file(planning, "returned") && f_record_file(planning, "draft.json") && !f_path(draft, sizeof(draft), planning, "draft.json") &&
        !f_hash(draft, digest) && f_record_is(planning, "returned", digest);
}

/* --- epics --- */

/* The project directory of a head's, <project>/heads/<id>. */
static bool project_of(const char *head, char project[F_PATH]) {
    char *end;
    if (f_copy(project, F_PATH, head) || !(end = strrchr(project, '/'))) return false;
    *end = '\0';
    if (!(end = strrchr(project, '/'))) return false;
    *end = '\0';
    return true;
}
/* The epic's records, for a head that plans a part of it. */
static bool epic_of(const char *head, char project[F_PATH], char epic[F_PATH], char id[128]) {
    char *line = plan_head_epic(head); bool found;
    if (!line) return false;
    line[strcspn(line, "\t")] = '\0';
    found = *line && strspn(line, "abcdefghijklmnopqrstuvwxyz0123456789_-") == strlen(line) && !f_copy(id, 128, line) &&
        project_of(head, project) && !f_format(epic, F_PATH, "%s/epics/%s", project, id);
    free(line);
    return found;
}
char *plan_head_epic(const char *directory) { return f_record_file(directory, "epic") ? f_record_text(directory, "epic") : NULL; }
bool plan_epic_root(const char *directory, char root[F_PATH]) {
    char project[F_PATH], epic[F_PATH], id[128], owner[64], head[F_PATH];
    if (!epic_of(directory, project, epic, id)) return false;
    f_record_copy(epic, "head", owner, sizeof(owner));
    if (!*owner || f_format(head, sizeof(head), "%s/heads/%s", project, owner)) return false;
    f_record_copy(head, "worktree", root, F_PATH);
    return *root && f_record_directory(root, ".");
}
void plan_epic_proposed(const char *directory) {
    static const char *const agents[] = {"HYDRA_HEAD_ID", "HYDRA_INSTANCE_ID", "HYDRA_WORKFLOW_STEP", "HYDRA_PLAN_ALLOW_AGENT"};
    char project[F_PATH], epic[F_PATH], id[128], checkout[F_PATH]; int input;
    char *argv[] = {(char *)f_hydra, (char *)"epic", (char *)"--advance", id, (char *)"-", NULL};
    if (!epic_of(directory, project, epic, id) || !f_record_file(epic, "plans")) return;
    f_record_copy(project, "repo-root", checkout, sizeof(checkout));
    if ((input = open("/dev/null", O_RDONLY)) < 0) return;
    (void)fflush(NULL);
    /* What it starts is the user's, not this agent's. */
    for (size_t i = 0; i < sizeof(agents) / sizeof(agents[0]); i++) (void)unsetenv(agents[i]);
    (void)f_detach(*checkout && f_record_directory(checkout, ".") ? checkout : NULL, input, argv);
    close(input);
}
