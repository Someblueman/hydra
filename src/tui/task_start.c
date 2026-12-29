#include "internal.h"
#include "actions.h"
#include "observations.h"
#include "terminals.h"
#include "work.h"
#include "setup_json.h"
#include "setup_model.h"
#include "planning_prompt.h"
#include "task_name.h"

/* Launch is explicit. Opening the control centre only observes the repository. */
void new_task_attach(struct app *app) {
    bool attached;
    if (!app->pending_task[0]) return;
    for (size_t i = 0; i < app->model.head_count; i++) {
        if (strcmp(app->model.heads[i].branch, app->pending_task)) continue;
        app->selected = i;
        app->run_row = app->task_row = false;
        app->search[0] = '\0';
        app->pending_task[0] = '\0';
        enter_view(app, 7);
        /* A terminal that stopped again right after its restart stays stopped. */
        attached = app->restart_pending ? native_terminal_attach_head(app, selected_head(app)) : native_terminal_attach(app);
        app->restart_pending = false;
        if (attached) native_workspace_show_terminal(app, true);
        return;
    }
}

/* The agents `hydra agent list` reports available, after the default one; "none" (a plain shell) is always last. */
#define TASK_AGENTS 16
struct task_agents { char names[TASK_AGENTS][65]; const char *options[TASK_AGENTS]; size_t count; };

static void agents_add(struct task_agents *a, const char *name) {
    size_t i;
    if (a->count >= TASK_AGENTS) return;
    for (i = 0; i < a->count; i++) if (!strcmp(a->names[i], name)) return;
    copy_text(a->names[a->count], sizeof(a->names[a->count]), name);
    a->options[a->count] = a->names[a->count];
    a->count++;
}

static bool task_agents(struct app *app, struct task_agents *a) {
    char output[8192], *line, *save = NULL;
    char *argv[] = {(char *)app->hydra, "agent", "list", NULL};
    memset(a, 0, sizeof(*a));
    if (run_captured(app, argv, output, sizeof(output), 5000L)) {
        show_result(app, "Agent selection unavailable", output);
        return false;
    }
    agents_add(a, "default agent");
    for (line = strtok_r(output, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char name[65], available[16];
        if (sscanf(line, "%64s %15s", name, available) == 2 && !strcmp(available, "yes") && strcmp(name, "none")) agents_add(a, name);
    }
    agents_add(a, "none");
    return true;
}

/* The task name shows the branch it becomes as it is typed. */
struct task_name_check { char hint[TEXT + 16]; };
static bool task_name_valid(void *context, const char *text, char *error, size_t capacity) {
    struct task_name_check *check = context;
    char branch[TEXT];
    if (!text[0]) { check->hint[0] = '\0'; snprintf(error, capacity, "A task needs a name"); return false; }
    if (!task_branch_name(text, branch, sizeof(branch))) {
        check->hint[0] = '\0';
        snprintf(error, capacity, "Needs a letter or digit to name its branch");
        return false;
    }
    snprintf(check->hint, sizeof(check->hint), "Branch: %s", branch);
    return true;
}

/* How the agent starts: with a plan agreed first, or on the objective. */
static const char *const task_starts[] = {"Plan first", "Just do it"};

/* One form: the task, its agent, its objective and how the agent starts
 * (*direct: "Just do it"). */
static bool task_form(struct app *app, char name[TEXT], char profile[TEXT], char *objective, size_t objective_size, bool *direct) {
    struct task_agents agents;
    struct task_name_check check = {"Becomes the branch and worktree name"};
    struct kt_textinput name_input, objective_input;
    struct kt_field fields[4];
    if (!task_agents(app, &agents)) return false;
    memset(fields, 0, sizeof(fields));
    kt_textinput_init(&name_input, name, TEXT);
    name_input.validate = task_name_valid; name_input.validate_context = &check;
    kt_textinput_init(&objective_input, objective, objective_size);
    objective_input.placeholder = "optional: leave empty to start with a conversation";
    fields[0].kind = KT_FIELD_TEXT; fields[0].label = "Task"; fields[0].input = &name_input; fields[0].hint = check.hint;
    fields[1].kind = KT_FIELD_CHOICE; fields[1].label = "Agent"; fields[1].options = agents.options;
    fields[1].option_count = agents.count;
    fields[2].kind = KT_FIELD_TEXT; fields[2].label = "Objective"; fields[2].input = &objective_input;
    fields[3].kind = KT_FIELD_CHOICE; fields[3].label = "Start"; fields[3].options = task_starts; fields[3].option_count = 2;
    fields[3].hint = "Plan first: nothing is implemented until you approve a plan. Just do it: the agent starts on the objective.";
    if (dialog_form_body(app, "New task", "Hydra creates the branch, its worktree and a terminal, and starts the agent there.",
                         fields, 4) != 0) return false;
    *direct = fields[3].choice == 1;
    profile[0] = '\0';
    if (fields[1].choice > 0 && fields[1].choice < agents.count) copy_text(profile, TEXT, agents.names[fields[1].choice]);
    return true;
}

/* "Just do it": the objective as the agent's first instruction, kept to its
 * own worktree and branch. */
static bool work_prompt(const char *name, const char *branch, const char *objective, const char *source, char *out, size_t size) {
    int n = snprintf(out, size,
        "Task: %s\nBranch: %s\nObjective: %s\n\n"
        "Work on this in this worktree and commit on branch %s when it is done. "
        "Never change the user's checkout at %s or any other branch.",
        name, branch, objective, branch, source);
    return n > 0 && (size_t)n < size;
}

/* The agent's first instruction: the planning handoff, or (Just do it) the
 * objective; none when there is nothing to say. */
static bool first_prompt(const char *name, const char *branch, const char *profile, const char *objective, bool direct,
                         char *out, size_t size) {
    char source[4096];
    if (!getcwd(source, sizeof(source))) copy_text(source, sizeof(source), "the checkout where Hydra runs");
    if (direct) return objective[0] && work_prompt(name, branch, objective, source, out, size);
    return (objective[0] || strcmp(profile, "none")) && planning_prompt(name, branch, profile, objective, source, true, out, size);
}

static void task_started(struct app *app, const char *name, const char *branch) {
    int n = -1;
    if (strcmp(name, branch))
        n = snprintf(app->notice, sizeof(app->notice), "Task \"%s\" started on branch %s; opening its agent pane...", name, branch);
    if (n < 0 || (size_t)n >= sizeof(app->notice))
        n = snprintf(app->notice, sizeof(app->notice), "Task started on branch %s; opening its agent pane...", branch);
    if (n < 0 || (size_t)n >= sizeof(app->notice))
        copy_text(app->notice, sizeof(app->notice), "Task started; opening its agent pane...");
    copy_text(app->pending_task, sizeof(app->pending_task), branch);
    app->restart_pending = false;
}

/* What the form was filled with stays until a task takes it. */
static void written_take(const struct app *app, char name[TEXT], char *objective, size_t size) {
    copy_text(name, TEXT, app->written.task);
    copy_text(objective, size, app->written.objective);
}

static void written_keep(struct app *app, const char *name, const char *objective) {
    copy_text(app->written.task, sizeof(app->written.task), name);
    copy_text(app->written.objective, sizeof(app->written.objective), objective);
}

/* A refusal, and that nothing the user wrote is lost. */
static void task_refused(struct app *app, const char *title, const char *output) {
    char text[8192 + 128];
    text_set(text, sizeof(text), "%s\n\nThe name and objective you wrote are kept: the New task form opens with them.", output);
    show_result(app, title, text);
}

void new_task_action(struct app *app) {
    char name[TEXT], branch[TEXT] = "", profile[TEXT] = "", objective[4096], output[8192], planning[16384];
    char *init[] = {(char *)app->hydra, "init", NULL};
    char *argv[10];
    size_t count = 0;
    bool direct = false;
    written_take(app, name, objective, sizeof(objective));
    if (!task_form(app, name, profile, objective, sizeof(objective), &direct)) return;
    written_keep(app, name, objective);
    if (!task_branch_name(name, branch, sizeof(branch))) return;
    if (run_captured(app, init, output, sizeof(output), 15000L)) {
        action_failed(app, "Registering this project did not finish", output);
        task_refused(app, "Could not register this project", output);
        return;
    }
    argv[count++] = (char *)app->hydra;
    argv[count++] = "spawn";
    argv[count++] = branch;
    if (profile[0]) { argv[count++] = "--profile"; argv[count++] = profile; }
    if (first_prompt(name, branch, profile, objective, direct, planning, sizeof(planning))) {
        argv[count++] = "--prompt"; argv[count++] = planning;
    }
    argv[count] = NULL;
    if (run_captured(app, argv, output, sizeof(output), 60000L)) {
        action_failed(app, "Starting a task did not finish", output);
        task_refused(app, "Task did not start; inspect the reported outcome", output);
        return;
    }
    written_keep(app, "", "");
    task_started(app, name, branch);
    native_observations_cancel(app, 0);
    native_observations_tick(app, true);
}

/* ---- A task on another host ---- */

/* The host's own agent inventory; the reason is shown when it cannot be read. */
static bool host_inventory(struct app *app, const char *host, struct setup_envelope *e) {
    char *argv[] = {(char *)app->hydra, "remote", "agents", (char *)host, "--json", NULL};
    size_t capacity = 65536;
    char *output = malloc(capacity);
    int status;
    bool read;
    if (!output) return false;
    status = run_captured(app, argv, output, capacity, 120000L);
    read = !setup_envelope_parse(e, output, strlen(output), status) && e->ok;
    if (!read) show_result(app, "Hydra could not read the host's agents", e->message[0] ? e->message : output);
    free(output);
    return read;
}

/* The agents that can run on the host: the ready one first, a plain shell last. */
static bool host_agents(struct app *app, const char *host, const char *ready, struct task_agents *a) {
    struct setup_envelope *e = calloc(1, sizeof(*e));
    bool read = e && host_inventory(app, host, e);
    const char *profile;
    size_t i;
    memset(a, 0, sizeof(*a));
    if (read && ready && setup_starts_heads(ready)) agents_add(a, ready);
    for (i = 0; read && i < e->agent_count; i++) if ((profile = setup_head_profile(&e->agents[i])) != NULL) agents_add(a, profile);
    if (a->count == TASK_AGENTS) a->count--;
    agents_add(a, "none");
    free(e);
    return read;
}

static bool host_task_form(struct app *app, const char *host, const char *project, struct task_agents *agents, char name[TEXT],
                           char *objective, size_t objective_size, const char **profile) {
    struct task_name_check check = {"Becomes the branch and worktree name"};
    struct kt_textinput name_input, objective_input;
    struct kt_field fields[3];
    char title[160], body[700];
    memset(fields, 0, sizeof(fields));
    kt_textinput_init(&name_input, name, TEXT);
    name_input.validate = task_name_valid; name_input.validate_context = &check;
    kt_textinput_init(&objective_input, objective, objective_size);
    objective_input.placeholder = "optional: leave empty to start with a conversation";
    fields[0].kind = KT_FIELD_TEXT; fields[0].label = "Task"; fields[0].input = &name_input; fields[0].hint = check.hint;
    fields[1].kind = KT_FIELD_CHOICE; fields[1].label = "Agent"; fields[1].options = agents->options;
    fields[1].option_count = agents->count; fields[1].hint = "The agents that can run on this host.";
    fields[2].kind = KT_FIELD_TEXT; fields[2].label = "Objective"; fields[2].input = &objective_input;
    snprintf(title, sizeof(title), "New task on %.120s", host);
    snprintf(body, sizeof(body), "Hydra creates the branch, its worktree and a terminal on %.120s, in %.300s, and starts the agent there.", host, project);
    if (dialog_form_body(app, title, body, fields, 3) != 0) return false;
    *profile = agents->names[fields[1].choice < agents->count ? fields[1].choice : agents->count - 1];
    return true;
}

/* What the host said, from the fleet command's envelope, and how to trust
 * the project's setup commands when that is what stopped it. */
static void host_refusal(struct app *app, const char *title, const char *output, const char *host, const char *project) {
    struct sj_token tokens[128];
    struct sj_doc d;
    char text[6000];
    size_t used;
    if (sj_parse(&d, output, strlen(output), tokens, 128) || (!sj_lines(&d, sj_path(&d, 0, "error.message"), text, sizeof(text)) && !text[0]))
        text_set(text, sizeof(text), "%s", output);
    used = strlen(text);
    if (strstr(text, "setup config is not trusted"))
        snprintf(text + used, sizeof(text) - used, "\nTo trust it on this host after your review:\nhydra fleet init %.120s --project %.300s -- --trust\n", host, project);
    task_refused(app, title, text);
}

bool new_task_on(struct app *app, const char *host, const char *project, const char *agent) {
    struct task_agents agents;
    const char *profile = "none";
    char name[TEXT], branch[TEXT] = "", objective[4096], output[8192], prompt[8192];
    char *init[] = {(char *)app->hydra, "fleet", "init", (char *)host, "--project", (char *)project, "--", "--profile", NULL, NULL};
    char *argv[] = {(char *)app->hydra, "fleet", "spawn", (char *)host, "--project", (char *)project, "--", branch,
                    "--profile", NULL, NULL, prompt, NULL};
    if (!host_agents(app, host, agent, &agents)) return false;
    written_take(app, name, objective, sizeof(objective));
    if (!host_task_form(app, host, project, &agents, name, objective, sizeof(objective), &profile)) return false;
    written_keep(app, name, objective);
    if (!task_branch_name(name, branch, sizeof(branch))) return false;
    init[8] = argv[9] = (char *)profile;
    if (objective[0] && work_prompt(name, branch, objective, project, prompt, sizeof(prompt))) argv[10] = "--prompt";
    if (run_captured(app, init, output, sizeof(output), 60000L)) {
        host_refusal(app, "Could not register the project on the host", output, host, project);
        return false;
    }
    if (run_captured(app, argv, output, sizeof(output), 300000L)) {
        host_refusal(app, "The task did not start; inspect the reported outcome", output, host, project);
        return false;
    }
    written_keep(app, "", "");
    return true;
}
