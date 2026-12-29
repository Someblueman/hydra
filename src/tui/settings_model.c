#include "settings.h"
/* The settings: their table, the document they are read from, their words and
 * the commands that change them. See settings.h. */

#define PLAN "hydra plan policy "
const struct setting settings_table[SETTINGS] = {
    [SETTING_HEADS] = {"agent.heads", GROUP_AGENTS, SET_AGENT, "New tasks",
        "The agent a new task starts with when you do not pick one. Without a choice here Hydra uses the only agent it finds, and asks when there are several.",
        "hydra agent default <name>", "", 0, 0},
    [SETTING_STEPS] = {"agent.steps", GROUP_AGENTS, SET_AGENT, "Steps of plans",
        "The agent that does the work in a plan's steps. A step can still name another one. Without a choice the agent that wrote the plan does its steps too.",
        "hydra agent default --steps <name>", "", 0, 0},
    [SETTING_HOST_LIMIT] = {"limit.host", GROUP_LIMITS, SET_NUMBER, "Agent runs at once",
        "How many runs without a terminal, such as the steps of plans, may work at the same time on this computer. The others wait their turn. 0 is no limit. Tasks you talk to are not counted.",
        "hydra admission configure", "0", 0, 1000},
    [SETTING_PROJECT_LIMIT] = {"limit.project", GROUP_LIMITS, SET_NUMBER, "Of those, in one project",
        "The same limit for each project, so that one project cannot take every place. 0 is no limit.",
        "hydra admission configure", "0", 0, 1000},
    [SETTING_DISK] = {"limit.disk", GROUP_LIMITS, SET_NUMBER, "Disk space to keep free",
        "Runs wait while the disk has less free space than this, in GB. 0 does not look at the disk.",
        "hydra admission configure", "0", 0, 100000},
    [SETTING_THEME] = {"tui.theme", GROUP_SCREEN, SET_CHOICE, "Colours",
        "How the control centre looks. The terminal's own colours follow your terminal's palette and background. t tries another one until you quit.",
        "hydra tui --set theme <name>", "", 0, 0},
    [SETTING_MOTION] = {"tui.motion", GROUP_SCREEN, SET_SWITCH, "Animation",
        "The marks of working steps move while something runs. Off keeps the screen still.",
        "hydra tui --set motion on|off", "", 0, 0},
    [SETTING_PULLS] = {"tui.pull-requests", GROUP_SCREEN, SET_CHOICE, "Check pull requests",
        "How often the control centre asks GitHub about the pull requests of your tasks, for their checks and reviews.",
        "hydra tui --set pull-requests <seconds>", "", 0, 0},
    [SETTING_PHONE] = {"phone.alerts", GROUP_PHONE, SET_SWITCH, "Alerts on your phone",
        "An alert on your phone when an agent asked something and nobody answered for a while. Install the ntfy app and subscribe to the address shown here once it is on. An alert names the project and the task, never the question.",
        "hydra notify phone on", "", 0, 0},
    [SETTING_PHONE_PAGE] = {"phone.page", GROUP_PHONE, SET_SWITCH, "Page for your phone",
        "A private page where you answer agents from your phone. It needs Tailscale on this computer and on your phone. Once it is on, run hydra phone in a terminal: it says what is left to do and pairs your phone.",
        "hydra phone start", "", 0, 0},
    [SETTING_PROJECT_HEADS] = {"project.heads", GROUP_PROJECT, SET_AGENT, "New tasks here",
        "The agent new tasks start with in this project only. It goes before the choice for every project.",
        "hydra agent default <name> --project", "", 0, 0},
    [SETTING_PROJECT_STEPS] = {"project.steps", GROUP_PROJECT, SET_AGENT, "Steps of plans here",
        "The agent that does the steps of plans in this project only. It goes before the choice for every project.",
        "hydra agent default --steps <name> --project", "", 0, 0},
    [SETTING_WAITING] = {"notify.waiting", GROUP_NOTIFY, SET_SWITCH, "When an agent needs you",
        "A desktop notification when an agent asks something or wants your permission. It names the task, never the question. At most one a minute for each task.",
        "hydra notify enable lifecycle.waiting", "", 0, 0},
    [SETTING_TURN] = {"notify.turn", GROUP_NOTIFY, SET_SWITCH, "When an agent is done",
        "A desktop notification when an agent is done and waits for what you say next.",
        "hydra notify enable lifecycle.turn-ended", "", 0, 0},
    [SETTING_REVIEW] = {"plan.review", GROUP_PLANS, SET_AGENT, "Reviewer",
        "An agent that reviews what every plan wants to land. You are asked unless it approves. A reviewer never does the work itself.",
        PLAN "--review <name>|off", "", 0, 0},
    [SETTING_ROUNDS] = {"plan.rounds", GROUP_PLANS, SET_NUMBER, "Rounds after a rejection",
        "How often work that a reviewer rejected goes back to its author before you are asked. 0 asks you at once.",
        PLAN "--rounds <n>", "1", 0, 5},
    [SETTING_PLAN_STEPS] = {"plan.steps", GROUP_PLANS, SET_NUMBER, "Steps at once",
        "How many steps of one plan may run side by side.",
        PLAN "--steps <n>", "2", 1, 16},
    [SETTING_PLAN_MINUTES] = {"plan.minutes", GROUP_PLANS, SET_NUMBER, "Minutes for a plan",
        "The time a plan may take, summed over its steps. A plan that asks for more is not accepted.",
        PLAN "--minutes <n>", "120", 1, 1440},
    [SETTING_PLAN_HEADS] = {"plan.heads", GROUP_PLANS, SET_NUMBER, "Branches for a plan",
        "How many branches, each with its own worktree, one plan may create.",
        PLAN "--heads <n>", "4", 1, 64},
    [SETTING_TOOLS] = {"plan.tools", GROUP_PLANS, SET_LIST, "Tools",
        "The programs the steps of a plan may start, such as npm. An agent is written profile:claude; the one that writes the plan and your choice for steps are always allowed.",
        PLAN "--allow-tool <tool>", "sh, git, make", 0, 0},
    [SETTING_PROTECTED] = {"plan.protected", GROUP_PLANS, SET_LIST, "Protected files",
        "You are asked before a plan's change to one of these can land. An entry is a file, a directory or a pattern such as *.sql.",
        PLAN "--protect <path>", "", 0, 0},
    [SETTING_PUSH] = {"plan.push", GROUP_PLANS, SET_TEXT, "Branches a plan may push",
        "A branch on origin, or a pattern such as hydra/*, that a plan may push its result to once you approved the plan. Empty: plans push nothing.",
        PLAN "--push <branch>|off", "", 0, 0},
};

/* ---- reading --------------------------------------------------------------- */

static void item_add(struct settings_list *list, const char *text) {
    if (list->count < SETTINGS_ITEMS && strlen(text) < sizeof(list->item[0])) copy_text(list->item[list->count++], sizeof(list->item[0]), text);
}

static void agent_add(struct settings_agents *list, const char *name) {
    if (list->count < SETTINGS_AGENTS && strlen(name) < sizeof(list->name[0])) copy_text(list->name[list->count++], sizeof(list->name[0]), name);
}

static void value_read(struct settings_model *m, const char *key, const char *value) {
    size_t i;
    if (!strcmp(key, "limit.queue")) { copy_text(m->queue, sizeof(m->queue), value); return; }
    if (!strcmp(key, "limit.labels")) { copy_text(m->labels, sizeof(m->labels), value); return; }
    for (i = 0; i < SETTINGS; i++) if (!strcmp(key, settings_table[i].key)) copy_text(m->value[i], sizeof(m->value[i]), value);
}

/* KIND, a name and a value. Rows of a kind or a name this version does not
 * know are passed over. */
static void row_read(struct settings_model *m, const char *kind, const char *name, const char *value) {
    if (!strcmp(kind, "V")) value_read(m, name, value);
    else if (!strcmp(kind, "L")) item_add(!strcmp(name, "plan.tools") ? &m->tools : &m->protect, value);
    else if (!strcmp(kind, "A")) agent_add(&m->agents[!strcmp(name, "steps") ? AGENTS_STEPS : AGENTS_HEADS], value);
    else if (!strcmp(kind, "P")) {
        m->project = true; m->registered = !strcmp(name, "registered");
        copy_text(m->project_name, sizeof(m->project_name), value);
    }
}

bool settings_parse(struct settings_model *m, const char *text) {
    char *copy = strdup(text), *line, *save = NULL;
    bool begun = false, ended = false;
    memset(m, 0, sizeof(*m));
    if (!copy) return false;
    for (line = strtok_r(copy, "\n", &save); line && !ended; line = strtok_r(NULL, "\n", &save)) {
        char *fields[3];
        if (!begun) { begun = !strcmp(line, "HYDRA_SETTINGS\t1"); if (!begun) break; continue; }
        if (!strcmp(line, "END")) ended = true;
        else if (split_fields(line, fields, 3) == 3) row_read(m, fields[0], fields[1], fields[2]);
    }
    free(copy);
    return ended;
}

/* ---- words ----------------------------------------------------------------- */

const char *settings_choice(enum setting_id id, size_t i, const char **words) {
    static const char *const themes[][2] = {{"dark", "dark"}, {"light", "light"}, {"terminal", "the terminal's own"}};
    static const char *const pulls[][2] = {{"60", "every minute"}, {"300", "every 5 minutes"}, {"900", "every 15 minutes"}, {"0", "never"}};
    if (id == SETTING_THEME && i < sizeof(themes) / sizeof(themes[0])) { *words = themes[i][1]; return themes[i][0]; }
    if (id == SETTING_PULLS && i < sizeof(pulls) / sizeof(pulls[0])) { *words = pulls[i][1]; return pulls[i][0]; }
    return NULL;
}

const struct settings_list *settings_items(const struct settings_model *m, enum setting_id id) {
    return id == SETTING_TOOLS ? &m->tools : &m->protect;
}

static const char *agent_word(const char *name) { return !strcmp(name, "none") ? "a plain terminal" : name; }

/* Who does it when nothing is chosen here. */
static void agent_text(const struct settings_model *m, enum setting_id id, char *out, size_t size) {
    const char *all = m->value[id == SETTING_PROJECT_STEPS ? SETTING_STEPS : SETTING_HEADS];
    if (m->value[id][0]) copy_text(out, size, agent_word(m->value[id]));
    else if (id == SETTING_HEADS) copy_text(out, size, "not chosen");
    else if (id == SETTING_STEPS) copy_text(out, size, "the plan's author");
    else if (id == SETTING_REVIEW) copy_text(out, size, "nobody");
    else if (all[0]) text_set(out, size, "as everywhere (%s)", agent_word(all));
    else copy_text(out, size, "as everywhere");
}

static void choice_text(const struct settings_model *m, enum setting_id id, char *out, size_t size) {
    const char *value, *words, *set = m->value[id];
    size_t i;
    if (!set[0]) set = settings_choice(id, 0, &words);
    for (i = 0; (value = settings_choice(id, i, &words)) != NULL; i++) if (!strcmp(value, set)) { copy_text(out, size, words); return; }
    if (id == SETTING_PULLS) text_set(out, size, "every %s seconds", set);
    else copy_text(out, size, set);
}

static void list_text(const struct settings_list *list, char *out, size_t size) {
    size_t i;
    out[0] = '\0';
    for (i = 0; i < list->count; i++) text_append(out, size, "%s%s", i ? ", " : "", list->item[i]);
}

/* The limits count in KiB; people in GB. */
static void disk_text(const char *kib, char *out, size_t size) {
    long long value = atoll(kib), gb = 1024LL * 1024LL;
    if (!value) copy_text(out, size, "not checked");
    else if (value % gb) text_set(out, size, "%lld MB", value / 1024LL);
    else text_set(out, size, "%lld GB", value / gb);
}

static void number_text(const struct settings_model *m, enum setting_id id, char *out, size_t size) {
    const char *value = m->value[id];
    if (id == SETTING_DISK) disk_text(value, out, size);
    else if ((id == SETTING_HOST_LIMIT || id == SETTING_PROJECT_LIMIT) && !strcmp(value, "0")) copy_text(out, size, "no limit");
    else copy_text(out, size, value);
}

/* Motion is on unless it was turned off; a notification is off without a line. */
static bool switched_on(const struct settings_model *m, enum setting_id id) {
    return id == SETTING_MOTION ? strcmp(m->value[id], "off") != 0 : m->value[id][0] != '\0';
}

void settings_value(const struct settings_model *m, enum setting_id id, char *out, size_t size) {
    switch (settings_table[id].kind) {
    case SET_AGENT: agent_text(m, id, out, size); break;
    case SET_SWITCH:
        if (settings_table[id].group == GROUP_PHONE && m->value[id][0]) text_set(out, size, "on, %s", m->value[id]);
        else copy_text(out, size, switched_on(m, id) ? "on" : "off");
        break;
    case SET_CHOICE: choice_text(m, id, out, size); break;
    case SET_NUMBER: number_text(m, id, out, size); break;
    case SET_LIST: list_text(settings_items(m, id), out, size); if (!out[0]) copy_text(out, size, "none"); break;
    default: copy_text(out, size, m->value[id][0] ? m->value[id] : "none"); break;
    }
    /* A plan policy that cannot be read says nothing about any of its settings. */
    if (!out[0] || (settings_table[id].group == GROUP_PLANS && !m->value[SETTING_PLAN_STEPS][0])) copy_text(out, size, "unknown");
}

bool settings_untouched(const struct settings_model *m, enum setting_id id) {
    char text[512];
    if (settings_table[id].kind != SET_LIST) return !strcmp(m->value[id], settings_table[id].fallback);
    list_text(settings_items(m, id), text, sizeof(text));
    return !strcmp(text, settings_table[id].fallback);
}

const char *settings_override(enum setting_id id) {
    const char *name = id == SETTING_THEME ? "HYDRA_TUI_THEME" : id == SETTING_MOTION ? "HYDRA_TUI_MOTION" :
        id == SETTING_PULLS ? "HYDRA_PR_REFRESH_SECONDS" : NULL;
    return name && getenv(name) && getenv(name)[0] ? name : NULL;
}

size_t settings_rows(const struct settings_model *m, enum setting_id out[SETTINGS]) {
    size_t i, count = 0;
    for (i = 0; i < SETTINGS; i++) if (settings_table[i].group < GROUP_PROJECT || m->project) out[count++] = (enum setting_id)i;
    return count;
}

enum setting_id settings_selected(const struct native_settings *s) {
    enum setting_id rows[SETTINGS];
    size_t count = settings_rows(&s->model, rows);
    return rows[s->selected < count ? s->selected : 0];
}

/* ---- commands -------------------------------------------------------------- */

static void add(struct settings_command *c, const char *word) {
    size_t i = 0;
    while (c->argv[i]) i++;
    if (i + 1U < SETTINGS_ARGV) c->argv[i] = (char *)word;
}

static void agent_command(struct settings_command *c, enum setting_id id, const char *value) {
    add(c, "agent"); add(c, "default"); add(c, value[0] ? value : "off");
    if (id == SETTING_STEPS || id == SETTING_PROJECT_STEPS) add(c, "--steps");
    if (id == SETTING_PROJECT_HEADS || id == SETTING_PROJECT_STEPS) add(c, "--project");
}

static void screen_command(struct settings_command *c, enum setting_id id, const char *value) {
    add(c, "tui"); add(c, "--set");
    add(c, settings_table[id].key + strlen("tui."));
    add(c, value[0] ? value : "default");
}

static void notify_command(struct settings_command *c, enum setting_id id, const char *value) {
    add(c, "notify"); add(c, value[0] ? "enable" : "disable");
    add(c, id == SETTING_WAITING ? "lifecycle.waiting" : "lifecycle.turn-ended");
}

/* All five limits are set at once: the others keep their value. */
static void limit_command(struct settings_command *c, const struct settings_model *m, enum setting_id id, const char *value) {
    static const enum setting_id limits[] = {SETTING_HOST_LIMIT, SETTING_PROJECT_LIMIT, SETTING_DISK};
    size_t i;
    add(c, "admission"); add(c, "configure");
    for (i = 0; i < 3U; i++) {
        text_set(c->text[i], sizeof(c->text[i]), "%.24s", limits[i] == id ? value : m->value[limits[i]]);
        if (limits[i] == id && id == SETTING_DISK) text_set(c->text[i], sizeof(c->text[i]), "%lld", atoll(value) * 1024LL * 1024LL);
        add(c, c->text[i]);
    }
    add(c, m->queue); add(c, m->labels);
}

static void plan_command(struct settings_command *c, enum setting_id id, const char *value, bool remove) {
    static const char *const options[SETTINGS] = {
        [SETTING_REVIEW] = "--review", [SETTING_ROUNDS] = "--rounds", [SETTING_PLAN_STEPS] = "--steps",
        [SETTING_PLAN_MINUTES] = "--minutes", [SETTING_PLAN_HEADS] = "--heads", [SETTING_PUSH] = "--push",
        [SETTING_TOOLS] = "--allow-tool", [SETTING_PROTECTED] = "--protect"};
    add(c, "plan"); add(c, "policy");
    add(c, !remove ? options[id] : id == SETTING_TOOLS ? "--remove-tool" : "--unprotect");
    add(c, value[0] ? value : "off");
}

static void phone_command(struct settings_command *c, enum setting_id id, const char *value) {
    if (id == SETTING_PHONE_PAGE) { add(c, "phone"); add(c, value[0] ? "start" : "stop"); return; }
    add(c, "notify"); add(c, "phone"); add(c, value[0] ? "on" : "off");
}
void settings_command(struct settings_command *c, const char *hydra, const struct settings_model *m, enum setting_id id,
                      const char *value, bool remove) {
    memset(c, 0, sizeof(*c));
    add(c, hydra);
    switch (settings_table[id].group) {
    case GROUP_AGENTS: case GROUP_PROJECT: agent_command(c, id, value); break;
    case GROUP_LIMITS: limit_command(c, m, id, value); break;
    case GROUP_SCREEN: screen_command(c, id, value); break;
    case GROUP_PHONE: phone_command(c, id, value); break;
    case GROUP_NOTIFY: notify_command(c, id, value); break;
    default: plan_command(c, id, value, remove); break;
    }
}
