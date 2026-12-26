#include "internal.h"
#include "setup_json.h"
#include "setup_model.h"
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

/* The agents `hydra agent list` reports available, after the project's
 * default; "none" (a plain shell) is always last. */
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
    agents_add(a, "project default");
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

/* The project's plan policy authorizes the head's own profile by default, so
 * the agent is told which agent it can give work to. */
static void planning_agent(const char *profile, char *tools, size_t tools_size, char *step, size_t step_size) {
    int a;
    if (!strcmp(profile, "none")) {
        copy_text(tools, tools_size, " (this head has no agent profile, so a plan from it can only run commands)");
        copy_text(step, step_size, "this head has no agent profile, so use run steps only; ");
        return;
    }
    a = snprintf(tools, tools_size, " and profile:%s", profile[0] ? profile : "<your profile>");
    if (a < 0 || (size_t)a >= tools_size) tools[0] = '\0';
    copy_text(step, step_size, "an agent step gives the worker agent its complete instructions; ");
}

static bool planning_prompt(const char *name, const char *branch, const char *profile, const char *objective, char *out, size_t size) {
    char tools[256], step[512], source[4096];
    int n;
    planning_agent(profile, tools, sizeof(tools), step, sizeof(step));
    if (!getcwd(source, sizeof(source))) copy_text(source, sizeof(source), "the checkout where Hydra runs");
    n = snprintf(out, size,
        "Task: %s\nBranch: %s\nDiscuss and plan this objective with the user: %s\n\n"
        "Hydra planning handoff: plan only; do not implement or run anything before the user approves the plan in Hydra. "
        "Never commit while planning, and never change the user's checkout at %s or any branch; write only your plan file in this worktree. "
        "Write a short plan; hydra plan schema prints its format on one screen. It states the objective, the steps in order and what counts as done: "
        "%sa run step gives a command such as [\"make\", \"check\"]; each done_when criterion names the run step that checks it. "
        "Steps run in order on one new worker branch; agent steps that change different files can run side by side on branches of their own (branch), which a merge step then brings together. Hydra commits the worker's changes after each agent step, and a check passes when its command exits 0 on that commit. "
        "By default the project's plan policy (hydra plan policy) allows tools sh, git, make%s; two steps at a time, at most 120 minutes per plan; no retries. "
        "Publish from this head with hydra plan propose <plan.json>. Hydra checks the plan at once and prints what to fix: fix it and publish again. "
        "Republish when the user asks for changes. "
        "If Hydra reports invalid_source, relay its message and recovery; never tell the user to start Hydra from a .hydra-worktrees directory. "
        "The user reviews the plan with hydra plan show and approves it with hydra plan approve or in the control centre; never approve or run a plan yourself. "
        "Requested changes and run updates arrive in this conversation as lines starting with Hydra:; after approval, follow and report the run but do not execute or modify it. "
        "A saved proposal is not approval or completed work.",
        name, branch, objective[0] ? objective : "Ask the user what they want to achieve, then discuss a plan.", source, step, tools);
    return n > 0 && (size_t)n < size;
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
    return (objective[0] || strcmp(profile, "none")) && planning_prompt(name, branch, profile, objective, out, size);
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

void new_task_action(struct app *app) {
    char name[TEXT] = "", branch[TEXT] = "", profile[TEXT] = "", objective[4096] = "", output[8192], planning[16384];
    char *init[] = {(char *)app->hydra, "init", NULL, NULL, NULL};
    char *argv[10];
    size_t count = 0;
    bool direct = false;
    if (!task_form(app, name, profile, objective, sizeof(objective), &direct)) return;
    if (!task_branch_name(name, branch, sizeof(branch))) return;
    if (profile[0]) { init[2] = "--profile"; init[3] = profile; }
    if (run_captured(app, init, output, sizeof(output), 15000L)) {
        action_failed(app, "Registering this project did not finish", output);
        show_result(app, "Could not register this project", output);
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
        show_result(app, "Task did not start; inspect the reported outcome", output);
        return;
    }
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
    show_result(app, title, text);
}

bool new_task_on(struct app *app, const char *host, const char *project, const char *agent) {
    struct task_agents agents;
    const char *profile = "none";
    char name[TEXT] = "", branch[TEXT] = "", objective[4096] = "", output[8192], prompt[8192];
    char *init[] = {(char *)app->hydra, "fleet", "init", (char *)host, "--project", (char *)project, "--", "--profile", NULL, NULL};
    char *argv[] = {(char *)app->hydra, "fleet", "spawn", (char *)host, "--project", (char *)project, "--", branch,
                    "--profile", NULL, NULL, prompt, NULL};
    if (!host_agents(app, host, agent, &agents)) return false;
    if (!host_task_form(app, host, project, &agents, name, objective, sizeof(objective), &profile)) return false;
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
    return true;
}
