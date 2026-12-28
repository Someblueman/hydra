#include "fleet/state/records.h"
#include "fleet/steps/steps.h"
#include <stdlib.h>

bool git_record_head(const char *tree, const char *directory, const char *name) {
    static const char *const head[] = {"rev-parse", "--verify", "HEAD", NULL};
    char *commit = git_answer(tree, head); bool saved = commit && f_record_put(directory, name, commit);
    free(commit);
    return saved;
}
static bool configured(const char *tree, const char *key) {
    const char *const args[] = {"config", key, NULL}; char *value = git_answer(tree, args); bool known = value && *value;
    free(value);
    return known;
}
void git_identity(const char *tree, const char *options[GIT_IDENTITY]) {
    /* An option that is not needed says what holds anyway. */
    options[0] = options[2] = "-c";
    options[1] = configured(tree, "user.name") ? "commit.gpgsign=false" : "user.name=Hydra";
    options[3] = configured(tree, "user.email") ? "commit.gpgsign=false" : "user.email=hydra@localhost";
}
