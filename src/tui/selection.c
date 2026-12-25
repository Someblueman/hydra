#include "internal.h"
bool text_matches(const char *text, const char *search) {
    size_t length = strlen(search);
    if (length == 0U) return true;
    while (*text != '\0') {
        if (strncasecmp(text, search, length) == 0) return true;
        text++;
    }
    return false;
}
bool head_matches(const struct head *head, const char *search) {
    if (search[0] == '\0') return true;
    return text_matches(head->branch, search) || text_matches(head->session, search) ||
           text_matches(head->group, search) || text_matches(head->profile, search) ||
           text_matches(head->remote_host, search) || text_matches(head->remote_project, search);
}
struct head *selected_head(struct app *app) {
    /* A selected run or remote task row in Work or Overview is not a head. */
    if (app->run_row || app->task_row || app->selected >= app->model.head_count) return NULL;
    if (!head_visible(app, &app->model.heads[app->selected])) return NULL;
    return &app->model.heads[app->selected];
}
void retarget_selection(struct app *app) {
    size_t index;
    if (selected_head(app) != NULL || app->run_row || selected_task(app)) return;
    app->task_row = false;
    for (index = 0U; index < app->model.head_count; index++) {
        if (head_visible(app, &app->model.heads[index])) {
            app->selected = index;
            return;
        }
    }
    app->selected = app->model.head_count;
    /* No head here: a remote task row can be the selection. */
    for (index = 0U; index < app->model.task_count; index++) {
        if (task_visible(app, &app->model.tasks[index])) { app->task_row = true; app->task_selected = index; return; }
    }
}
static bool move_workspace_selection(struct app *app, int direction) {
    switch (app->view) {
        case 8: statistics_move(app, direction); return true;
        case 7: outline_move(app, direction); work_selection_changed(app); return true;
        case 6: hosts_move(app, direction); return true;
        default: return false;
    }
}

void move_selection(struct app *app, int direction) {
    size_t index;
    if (move_workspace_selection(app, direction)) return;
    retarget_selection(app);
    if (selected_head(app) == NULL) return;
    if (direction > 0) {
        for (index = app->selected + 1U; index < app->model.head_count; index++) {
            if (head_visible(app, &app->model.heads[index])) {
                app->selected = index;
                return;
            }
        }
        return;
    }
    index = app->selected;
    while (index > 0U) {
        index--;
        if (head_visible(app, &app->model.heads[index])) {
            app->selected = index;
            return;
        }
    }
}
size_t marked_index(const struct app *app, const char *branch) {
    size_t index;
    for (index = 0U; index < app->marked_count; index++) {
        if (strcmp(app->marked[index], branch) == 0) return index;
    }
    return MAX_HEADS;
}
void toggle_mark(struct app *app) {
    struct head *head = selected_head(app);
    size_t index;
    if (head == NULL) return;
    if (head_remote(head)) { work_selection_notice(app, "Remote heads are not marked: removal and grouping run on their host"); return; }
    index = marked_index(app, head->branch);
    if (index < app->marked_count) {
        app->marked_count--;
        if (index < app->marked_count) {
            memmove(app->marked[index], app->marked[index + 1U],
                    (app->marked_count - index) * sizeof(app->marked[0]));
        }
    } else if (app->marked_count < MAX_HEADS) {
        copy_text(app->marked[app->marked_count++], TEXT, head->branch);
    }
}
void select_all_visible(struct app *app) {
    size_t index;
    app->marked_count = 0U;
    for (index = 0U; index < app->model.head_count; index++) {
        if (head_visible(app, &app->model.heads[index]) && !head_remote(&app->model.heads[index])) {
            copy_text(app->marked[app->marked_count++], TEXT, app->model.heads[index].branch);
        }
    }
}
size_t run_index(const struct app *app, const char *run) {
    size_t i;
    for (i = 0; app->workflows && run && i < app->workflows->run_count; i++)
        if (!strcmp(app->workflows->runs[i].id, run)) return i;
    return SIZE_MAX;
}

const struct head *head_for_branch(const struct app *app, const char *branch) {
    size_t index;
    for (index = 0U; index < app->model.head_count; index++) {
        if (strcmp(app->model.heads[index].branch, branch) == 0) return &app->model.heads[index];
    }
    return NULL;
}
