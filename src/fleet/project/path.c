#include "fleet/project/project.h"
#include "fleet/state/heads.h"
#include "fleet/state/project.h"
#include "fleet/state/records.h"
#include <stdio.h>
#include <stdlib.h>

int path_command(int argc, char **argv) {
    char *git[] = {(char *)"git", (char *)"branch", (char *)"--show-current", NULL}, *here = argc && *argv[0] ? NULL : f_answer_line(git), path[F_PATH] = "";
    const char *branch = here ? here : argc ? argv[0] : ""; struct f_head head; bool found = false;
    if (argc > 1) fprintf(stderr, "Error: unexpected argument '%s'\nNext: run hydra path [<branch>]\n", argv[1]);
    else if (!*branch || !f_head_of_branch(branch, &head)) fprintf(stderr, "Error: no Hydra head for branch '%s' in this project\nNext: see the heads with hydra list\n", branch);
    else {
        f_record_copy(head.directory, "worktree", path, sizeof(path));
        if ((found = *path || f_project_tree(head.project, head.id, path))) puts(path);
    }
    free(here);
    return found ? 0 : 1;
}
