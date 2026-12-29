#include "internal.h"
#include "actions.h"
#include "setup_flow.h"
/* What a ready host offers: put a project on it, start a task in that
 * project, or show its work. The CLI plans and copies the project
 * (`hydra remote project`); nothing is copied before its plan is approved. */

/* The Git checkout around the working directory, or "". */
void setup_repository_here(char *out, size_t size) {
    char path[1024], git[1100];
    char *slash;
    out[0] = '\0';
    if (!getcwd(path, sizeof(path))) return;
    while (path[0]) {
        snprintf(git, sizeof(git), "%s/.git", path);
        if (!access(git, F_OK)) { copy_text(out, size, path); return; }
        if (!(slash = strrchr(path, '/'))) return;
        *slash = '\0';
    }
}

/* A path as typed: ~ expanded and absolute; empty only where allowed. */
static bool path_valid(const char *typed, char *out, size_t size) {
    return setup_config_expand(typed, getenv("HOME"), out, size) && out[0] == '/';
}

static bool repository_valid(void *context, const char *text, char *error, size_t capacity) {
    char path[1024];
    (void)context;
    if (path_valid(text, path, sizeof(path)) && !access(path, F_OK)) return true;
    snprintf(error, capacity, "Needs a folder on this machine: an absolute path or ~/...");
    return false;
}

static bool target_valid(void *context, const char *text, char *error, size_t capacity) {
    (void)context;
    if (!text[0] || (text[0] == '/' && text[1] && text[strlen(text) - 1] != '/')) return true;
    snprintf(error, capacity, "Needs an absolute path on the host that does not end in /");
    return false;
}

void setup_project_ask(struct app *app, struct native_setup *s) {
    struct kt_textinput from_input, to_input;
    struct kt_field fields[2];
    char from[1024], to[SETUP_ARG_TEXT], title[200];
    bool other = strcmp(s->here, s->current->project_repository) != 0;
    copy_text(from, sizeof(from), s->project_from[0] ? s->project_from : other ? s->here : "");
    copy_text(to, sizeof(to), s->project_to);
    memset(fields, 0, sizeof(fields));
    kt_textinput_init(&from_input, from, sizeof(from)); from_input.validate = repository_valid;
    kt_textinput_init(&to_input, to, sizeof(to)); to_input.validate = target_valid;
    to_input.placeholder = "optional: its name in the home directory there";
    fields[0].kind = KT_FIELD_TEXT; fields[0].label = "Repository on this machine"; fields[0].input = &from_input;
    fields[1].kind = KT_FIELD_TEXT; fields[1].label = "Path on the host"; fields[1].input = &to_input;
    snprintf(title, sizeof(title), "Put a project on %.120s", s->name);
    if (dialog_form_body(app, title, "The host gets the branch you have checked out, at its last commit. You see the plan before anything is copied.",
                         fields, 2) != 0) return;
    if (!path_valid(from, s->project_from, sizeof(s->project_from))) return;
    copy_text(s->project_to, sizeof(s->project_to), to);
    setup_project_start(app, s);
}

static void put_project(struct app *app, struct native_setup *s) {
    s->project_from[0] = s->project_to[0] = '\0';
    if (s->current->project_path[0] || !s->here[0]) { setup_project_ask(app, s); return; }
    copy_text(s->project_from, sizeof(s->project_from), s->here);
    setup_project_start(app, s);
}

static void start_task(struct app *app, struct native_setup *s) {
    char name[sizeof(s->name)];
    if (!s->current->project_path[0]) {
        snprintf(s->notice, sizeof(s->notice), "A task needs a project on %.120s first", s->name);
        return;
    }
    copy_text(name, sizeof(name), s->name);
    if (!new_task_on(app, name, s->current->project_path, setup_ready_agent(s->current))) return;
    setup_done_follow(app, s);
    notice_set(app, "Task started on %.100s; it appears here as soon as the host answers", name);
}

void setup_done_enter(struct app *app, struct native_setup *s) {
    switch (setup_done_choice(s->current, s->selected)) {
    case SETUP_DONE_PROJECT: put_project(app, s); break;
    case SETUP_DONE_TASK: start_task(app, s); break;
    default: setup_done_follow(app, s); break;
    }
}
