#include "internal.h"
#include "actions.h"
#include "observations.h"
#include "attention.h"
#include "inbox_internal.h"

/* Repairs that Inbox offers for what is left over or broken. */

/* c: runs the finding's recorded check, with its output in the viewer. */
void recovery_check_action(struct app *app, size_t index) {
    struct recovery found;
    const struct recovery *item = &found;
    char command[TEXT], *argv[16], *save = NULL, *word, output[8192], title[TEXT + 64], detail[1024];
    size_t count = 0U;
    int status;
    if (index >= app->model.recovery_count) return;
    /* The model may be replaced while the check runs. */
    found = app->model.recovery[index];
    copy_text(command, sizeof(command), item->action);
    word = strtok_r(command, " ", &save);
    if (!word) { copy_text(app->notice, sizeof(app->notice), "No check is recorded for this finding"); return; }
    argv[count++] = (char *)app->hydra;
    if (strcmp(word, "hydra") != 0) argv[count++] = word;
    while ((word = strtok_r(NULL, " ", &save)) != NULL && count < 15U) argv[count++] = word;
    argv[count] = NULL;
    recovery_explain(item, title, sizeof(title), detail, sizeof(detail));
    notice_set(app, "Running %s...", item->action);
    status = run_captured(app, argv, output, sizeof(output), 30000L);
    if (status == 0) notice_set(app, "Check finished: %s", item->action);
    else notice_set(app, "Check failed (exit %d): %s", status, item->action);
    show_result(app, title, output[0] ? output : "The check produced no output.");
}

static bool orphan_removal_confirmed(struct app *app, const struct recovery *item) {
    char body[1024];
    snprintf(body, sizeof(body), "Remove leftover worktree %.300s?\n\nDeletes only that directory; the branch is kept.", item->label);
    if (dialog_confirm(app, "Remove leftover worktree", body, "Remove", true)) return true;
    copy_text(app->notice, sizeof(app->notice), "Removal cancelled; nothing changed");
    return false;
}

/* Remove the selected leftover worktree through hydra gc, scoped
 * to its path. Worktrees with uncommitted changes are never offered; gc keeps
 * its own dirty refusal and the UI never adds --include-dirty. */
void recovery_remove_action(struct app *app, size_t index) {
    struct recovery found;
    const struct recovery *item = &found;
    char path[SOURCE_TEXT], output[8192];
    char *argv[] = {(char *)app->hydra, (char *)"gc", (char *)"--policy", (char *)"orphaned", (char *)"--apply", (char *)"--path", path, NULL};
    if (index >= app->model.recovery_count) return;
    /* The model may be replaced while the dialog is open. */
    found = app->model.recovery[index];
    if (!strcmp(item->kind, "orphan-worktree-dirty")) {
        copy_text(app->notice, sizeof(app->notice), "This worktree has uncommitted changes, so Hydra keeps it; review the work there first");
        return;
    }
    if (strcmp(item->kind, "orphan-worktree") != 0 || !item->source[0]) {
        copy_text(app->notice, sizeof(app->notice), "x removes leftover worktrees only; c runs this finding's check");
        return;
    }
    if (!orphan_removal_confirmed(app, item)) return;
    copy_text(path, sizeof(path), item->source);
    notice_set(app, "Removing leftover worktree %.200s...", path);
    if (run_captured(app, argv, output, sizeof(output), 60000L) == 0 && strstr(output, "removed-orphan\t") != NULL) {
        notice_set(app, "Removed leftover worktree %.200s; the branch is kept", path);
    } else {
        copy_text(app->notice, sizeof(app->notice), "The worktree was not removed; see output");
        action_failed(app, "Removing a leftover worktree did not finish", output);
        show_result(app, "REMOVAL OUTPUT", output[0] ? output : "The removal produced no output.");
    }
    native_observations_tick(app, true);
}
