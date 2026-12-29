#include "internal.h"
#include "actions.h"
#include "capture.h"
#include "diff.h"
#include "loop.h"
#include "plan_view.h"
#include "remote_view.h"
#include "settings_page.h"
#include "work.h"
#include "attention.h"
#include "inbox.h"
#include "hosts.h"
#include "diff_page.h"
/* The command list (:): every key that does something where the user is, then
 * the CLI commands below, in plain words with what each would do to the
 * selected work. Typing searches the titles and, ranked lower, the names of
 * the keys file and the CLI. Read-only commands run captured and open in the
 * output viewer; only switch and dashboard need the terminal, and say so. */

/* Words for a key's action. @ in the detail stands for what is selected. An
 * action without words here only moves or scrolls and is not listed. */
struct words { const char *title, *detail; };
static const struct words key_words[KEY_ACTIONS] = {
    [KEY_REVIEW_OPEN] = {"Open the reference", "Follow the link under the cursor"},
    [KEY_REVIEW_REFERENCE] = {"Add a reference", "Attach a log, transcript or pull request to this review"},
    [KEY_REVIEW_LOG] = {"Read the full log", "The whole output of the check"},
    [KEY_REVIEW_RELOAD] = {"Read the review again", "From the run's records"},

    [KEY_INBOX_OPEN] = {"Open the item", "@"},
    [KEY_INBOX_APPROVE] = {"Approve", "@"},
    [KEY_INBOX_REJECT] = {"Refuse", "@"},
    [KEY_INBOX_REPLY] = {"Reply to the agent", "@"},
    [KEY_INBOX_REVIEW] = {"Review the evidence", "@"},
    [KEY_INBOX_SEEN] = {"Put it away", "Moves it to Seen; it decides nothing"},
    [KEY_INBOX_RESUME] = {"Start it again", "@"},
    [KEY_INBOX_RETURN] = {"Send it back to the agent", "With a note from you"},
    [KEY_INBOX_LAND] = {"Land the result", "Merge the verified commit into your branch; nothing is pushed"},
    [KEY_INBOX_GOTO] = {"Open it in Work", "@"},
    [KEY_INBOX_CHECK] = {"Run the repair's check", "@"},
    [KEY_INBOX_REMOVE] = {"Remove the leftover", "@"},

    [KEY_STATS_OPEN] = {"Open the run or session", "The evidence behind the numbers"},
    [KEY_STATS_RANGE] = {"Change the time range", "24 hours, 7 days or everything recorded"},
    [KEY_STATS_FILTER] = {"Filter the list", "By name, as you type"},
    [KEY_STATS_GRAPH] = {"Show the charts or the table", "Where there is room for only one"},
    [KEY_STATS_WORKFLOW] = {"Show one plan or workflow", "Step through them; the last step shows all"},
    [KEY_STATS_METRIC] = {"Chart another number", "Step through what was measured"},
    [KEY_STATS_COHORTS] = {"Compare the remote hosts", "Runs in groups, by host and kind of work"},
    [KEY_STATS_LOCATION] = {"Show one place", "This machine, one host, or both"},
    [KEY_STATS_ATTENTION] = {"Show only runs that need you", "Press again for all of them"},
    [KEY_STATS_RESET] = {"Clear the filters", "Show every run again"},

    [KEY_HOSTS_OPEN] = {"Open the host", "@"},
    [KEY_HOSTS_ADD] = {"Add a host", "Set up a machine over SSH; you approve each change there"},
    [KEY_HOSTS_EDIT] = {"Edit the host", "@"},
    [KEY_HOSTS_REMOVE] = {"Remove the unfinished setup", "@"},
    [KEY_HOSTS_RETRY] = {"Ask the hosts again", "Read what runs on them now"},
    [KEY_HOSTS_ONBOARDING] = {"Open onboarding", "The qualification of remote hosts"},
    [KEY_HOSTS_FILTER] = {"Filter the hosts", "By name"},
    [KEY_SETUP_CONTINUE] = {"Go on with the setup", "The next step waits for you"},
    [KEY_SETUP_CANCEL] = {"Stop this step", "What is done stays done"},
    [KEY_SETUP_BACKGROUND] = {"Leave it running", "The setup goes on while you work"},
    [KEY_SETUP_DETAILS] = {"Show the setup's details", "The steps and what they reported"},

    [KEY_ONB_OPEN] = {"Open the candidate", "Its checks and evidence"},
    [KEY_ONB_FIND] = {"Find candidates", "Look for hosts to qualify"},
    [KEY_ONB_QUALIFY] = {"Qualify the candidate", "Run its checks"},
    [KEY_ONB_REVIEW] = {"Review the candidate", "Accept or refuse it"},
    [KEY_ONB_INTENT] = {"Show the intent", "What would be applied"},
    [KEY_ONB_CHANGES] = {"Show the changes", "What is different from last time"},
    [KEY_ONB_STATE] = {"Filter by state", "Step through the states"}, [KEY_ONB_SOURCE] = {"Filter by source", "Step through where they came from"},
    [KEY_ONB_PLATFORM] = {"Filter by platform", "Step through the platforms"}, [KEY_ONB_LABEL] = {"Filter by label", "Step through the labels"},
    [KEY_ONB_SEARCH] = {"Search the candidates", "By name"}, [KEY_ONB_CLEAR] = {"Clear the filters", "Show every candidate again"},
    [KEY_ONB_EXPORT] = {"Open an export", "A file saved on another machine"}, [KEY_ONB_RELOAD] = {"Read the candidates again", "From the saved export"},
    [KEY_ONB_CONTINUE] = {"Back to the list", "Every candidate"}, [KEY_ONB_APPLY] = {"Apply the intent", "Asks before it changes anything"},
    [KEY_ONB_STATUS] = {"Read the status again", "Where the hosts are now"}, [KEY_ONB_CANCEL] = {"Stop it", "What is done stays done"},
    [KEY_ONB_BACKGROUND] = {"Back to Hosts", "It goes on in the background"},

    [KEY_DIFF_NOTE] = {"Write a note on this line", "For the agent of @"},
    [KEY_DIFF_NOTE_REMOVE] = {"Remove the note", "The one on this line"},
    [KEY_DIFF_SEND] = {"Send the notes", "To the agent of @"},
    [KEY_DIFF_SEEN] = {"Mark the file seen", "And go on to the next"},
    [KEY_DIFF_LAND] = {"Land the result", "Merge @ into your branch; nothing is pushed"},
    [KEY_DIFF_TALK] = {"Talk to the agent", "@"},

    [KEY_HEADS_OPEN] = {"Open", "@"},
    [KEY_HEADS_TALK] = {"Talk to the agent", "@"},
    [KEY_FLOW_OPEN] = {"Open the step's conversation", "What its agent said and did"},
    [KEY_PLAN_PROPOSAL] = {"Review the proposed plan", "The one the agent published"},
    [KEY_PLAN_VALIDATE] = {"Validate the plan", "Compile it and check it against your limits"},
    [KEY_PLAN_RETURN] = {"Request changes to the plan", "Send it back to the agent with a note"},
    [KEY_PLAN_EXECUTE] = {"Approve the plan and run it", "Exactly this revision"},
    [KEY_PLAN_LAND] = {"Land the result", "Merge the verified commit into your branch; nothing is pushed"},
    [KEY_PLAN_REVIEW] = {"Review the result", "What the checks proved"},
    [KEY_PLAN_STATUS] = {"Show the run's status", "Its steps and what waits"},
    [KEY_EPIC_OPEN] = {"Open the part", "Its planning conversation, plan or run"},
    [KEY_EPIC_APPROVE] = {"Approve the epic and run it", "Every part with a plan; the others stop for you"},
    [KEY_EPIC_READ] = {"Read the plans of the epic", "Every part, what it needs and what it does"},
    [KEY_EPIC_LAND] = {"Land the epic", "Merge the results of its parts into your branch; nothing is pushed"},
    [KEY_EPIC_RETRY] = {"Run the part again", "Its plan, from the epic's branch as it is now"},
    [KEY_EPIC_PAUSE] = {"Pause the epic, or go on", "Paused, parts that run finish and nothing else starts"},
    [KEY_RUN_APPROVE] = {"Approve the waiting step", "@"},
    [KEY_RUN_REJECT] = {"Refuse the waiting step", "@"},
    [KEY_RUN_RESUME] = {"Resume the run", "@"},
    [KEY_RUN_CANCEL] = {"Cancel the run", "@"},
    [KEY_HEAD_REMOVE] = {"Remove", "Close @ and delete its worktree; the branch stays"},
    [KEY_HEAD_MARK] = {"Mark", "Then remove or group several heads at once"},
    [KEY_HEAD_MARK_ALL] = {"Mark every head in the list", "Then remove or group them together"},
    [KEY_HEAD_GROUP] = {"Group the marked heads", "To follow them together"},
    [KEY_TASK_NEW] = {"New task", "Start an agent on a branch of its own, with a plan first or without"},
    [KEY_HEADS_SEARCH] = {"Filter the heads", "By name, as you type"},
    [KEY_HEADS_LOCATION] = {"Show one place", "This machine, one host, or all of them"},
    [KEY_HEADS_RETRY] = {"Ask the host again", "Read what runs there now"},
    [KEY_HEAD_DIFF] = {"Look at the changes", "What @ changed since its branch began"},
    [KEY_HEAD_TECHNICAL] = {"Show or hide technical details", "Identities, sources and the compiled plan"},
    [KEY_WS_ZOOM] = {"Zoom this pane", "Press again for all of them"},
    [KEY_WS_SPLIT] = {"Show two agents side by side", "The selected one and the next"},

    [KEY_VIEW_1] = {"Go to Work", "Your heads, plans and runs"},
    [KEY_VIEW_2] = {"Go to Inbox", "Everything that waits for you"},
    [KEY_VIEW_3] = {"Go to Hosts", "This machine and the ones you added"},
    [KEY_VIEW_4] = {"Go to Stats", "Time, tokens and results"},
    [KEY_SETTINGS_CHANGE] = {"Change this setting", "@"},
    [KEY_VIEW_5] = {"Go to Settings", "Agents, notifications, limits, plans, colours"},
    [KEY_THEME] = {"Change the theme", "The terminal's own colours, dark or light"},
    [KEY_REFRESH] = {"Read everything again", "Hydra also does this by itself"},
    [KEY_HELP] = {"Show every key", "For this screen and everywhere"},
    [KEY_QUIT] = {"Quit Hydra", "Agents go on working"},
};

enum palette_scope { ACTION_GLOBAL, ACTION_HEAD, ACTION_COMPARE, ACTION_SPAWN, ACTION_REMOVE, ACTION_IMPORT,
                     ACTION_FAILED, ACTION_THEME, ACTION_LEAVE, ACTION_LEAVE_HEAD, ACTION_INTERRUPT, ACTION_LAND, ACTION_DIFF };
/* twin: the key that does the same; listed with its words where it applies. */
struct palette_command {
    const char *name;
    struct words words;
    const char *command, *subcommand;
    enum palette_scope scope;
    enum key_action twin;
};

static const struct palette_command palette_commands[] = {
    {"diff", {"Look at the changes", "What @ changed since its branch began"}, NULL, NULL, ACTION_DIFF, KEY_HEAD_DIFF},
    {"claims", {"Claims", "Files that heads said they will change"}, "claim", "list", ACTION_GLOBAL, 0},
    {"scopes", {"Scopes", "The parts of the project @ stays within"}, "scope", "show", ACTION_HEAD, 0},
    {"resources", {"Resources", "Ports and locks @ holds"}, "resource", "status", ACTION_HEAD, 0},
    {"approvals", {"Approval gates", "What @ needs approved before it can go on"}, "gate", "status", ACTION_HEAD, 0},
    {"collisions", {"Collisions with another head", "Files that both @ and another head changed"}, "collision", NULL, ACTION_COMPARE, 0},
    {"status", {"Status", "The heads and sessions of this project, as text"}, "status", NULL, ACTION_GLOBAL, 0},
    {"doctor", {"Recovery inspection", "Check Hydra's records and what was left behind (hydra doctor)"}, "doctor", NULL, ACTION_GLOBAL, 0},
    {"regenerate", {"Regenerate the terminals", "Start the sessions again that are gone, in their worktrees"}, "regenerate", NULL, ACTION_GLOBAL, 0},
    {"spawn", {"New task", "Start an agent on a branch of its own"}, NULL, NULL, ACTION_SPAWN, KEY_TASK_NEW},
    {"kill", {"Remove", "Close @ and delete its worktree; the branch stays"}, NULL, NULL, ACTION_REMOVE, KEY_HEAD_REMOVE},
    {"import", {"Import plan files", "A draft and an acceptance file from disk"}, NULL, NULL, ACTION_IMPORT, 0},
    {"land", {"Land the result", "Merge the verified commit into your branch; nothing is pushed"}, NULL, NULL, ACTION_LAND, KEY_PLAN_LAND},
    {"failed", {"What went wrong", "Actions that did not finish since Hydra started, with their output"}, NULL, NULL, ACTION_FAILED, 0},
    {"theme", {"Change the theme", "The terminal's own colours, dark or light"}, NULL, NULL, ACTION_THEME, KEY_THEME},
    {"switch", {"Switch to its terminal", "Leaves Hydra and opens @ in tmux"}, "switch", NULL, ACTION_LEAVE_HEAD, 0},
    {"dashboard", {"Dashboard", "Leaves Hydra; the terminals of all heads side by side in tmux"}, "dashboard", NULL, ACTION_LEAVE, 0},
    {"interrupt", {"Interrupt the remote agent", "Sends Ctrl-C to @; its files stay"}, NULL, NULL, ACTION_INTERRUPT, 0}
};
#define PALETTE_COMMANDS (sizeof(palette_commands) / sizeof(palette_commands[0]))
#define PALETTE_DIALOG 3U

/* Runs a command that needs the terminal: the control centre steps aside,
 * the command's output stays up until Enter, then the screen is repainted.
 * Only switch and dashboard still do this; everything else is captured. */
static int run_argv(struct app *app, char *const argv[]) {
    struct terminal_loan loan;
    posix_spawnattr_t attributes;
    pid_t pid;
    int status = 0, error;
    if (!terminal_lend(app, &loan, false)) return -1;
    printf("\033[H\033[2J");
    fflush(stdout);
    child_spawn_attributes(&attributes, 0);
    error = posix_spawnp(&pid, app->hydra, NULL, &attributes, argv, environ);
    posix_spawnattr_destroy(&attributes);
    if (error != 0) {
        fprintf(stderr, "hydra action: %s\n", strerror(error));
        status = 1;
    } else if (waitpid(pid, &status, 0) < 0) {
        status = 1;
    }
    printf("\nPress Enter to return to Hydra...");
    fflush(stdout);
    terminal_await_enter();
    if (!terminal_return(app, &loan)) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

static void palette_theme(struct app *app) {
    char text[64];
    app->theme = (app->theme + 1) % 3;
    snprintf(text, sizeof(text), "Theme: %s%s", theme_name(app->theme), app->no_color ? " (NO_COLOR)" : "");
    toast(app, KT_TOAST_INFO, text);
}

/* Runs a CLI command with its output captured into the viewer. */
static void palette_capture(struct app *app, const struct palette_command *chosen, char *const argv[]) {
    char output[8192], title[TEXT];
    int status;
    notice_set(app, "Running %s...", chosen->name);
    status = run_captured(app, argv, output, sizeof(output), 30000L);
    app->notice[0] = '\0';
    snprintf(title, sizeof(title), status ? "%s (exit %d)" : "%s", chosen->words.title, status);
    if (status) action_failed(app, title, output);
    show_result(app, title, output[0] ? output : "The command produced no output.");
}

static bool palette_local(struct app *app, const struct palette_command *chosen) {
    switch (chosen->scope) {
    case ACTION_SPAWN: new_task_action(app); return true;
    case ACTION_REMOVE: remove_heads_action(app); return true;
    case ACTION_IMPORT: native_plan_import(app); return true;
    case ACTION_FAILED: actions_failed_show(app); return true;
    case ACTION_THEME: palette_theme(app); return true;
    case ACTION_LAND: work_land(app); return true;
    case ACTION_DIFF: diff_open(app); return true;
    default: return false;
    }
}

/* A remote head's own commands run on its host: removing it interrupts its
 * agent there, and head commands are refused here. True when handled. */
static bool palette_remote(struct app *app, const struct palette_command *chosen, const struct head *head, bool head_needed) {
    bool remote = head && head_remote(head);
    if (chosen->scope == ACTION_INTERRUPT || (chosen->scope == ACTION_REMOVE && remote)) {
        if (remote) fleet_action(app);
        else copy_text(app->notice, sizeof(app->notice), "Select a remote head to interrupt");
        return true;
    }
    if (!head_needed || !remote) return false;
    copy_text(app->notice, sizeof(app->notice), "That command runs on the head's host; a attaches, x interrupts");
    return true;
}

static void palette_command(struct app *app, const struct palette_command *chosen) {
    struct head *head = selected_head(app);
    char other[TEXT] = "", branch[TEXT];
    char *argv[6]; /* executable, command, subcommand, head, comparison, NULL */
    size_t count = 0U;
    bool head_needed = chosen->scope == ACTION_HEAD || chosen->scope == ACTION_COMPARE || chosen->scope == ACTION_LEAVE_HEAD;
    if (palette_remote(app, chosen, head, head_needed) || palette_local(app, chosen)) return;
    if (head_needed && head == NULL) { copy_text(app->notice, sizeof(app->notice), "Select a head for that command"); return; }
    argv[count++] = (char *)app->hydra;
    argv[count++] = (char *)chosen->command;
    if (chosen->subcommand != NULL) argv[count++] = (char *)chosen->subcommand;
    /* The model may be replaced while a prompt is open. */
    if (head_needed) { copy_text(branch, sizeof(branch), head->branch); argv[count++] = branch; }
    if (chosen->scope == ACTION_COMPARE) {
        if (prompt_text(app, "Compare with head: ", other, sizeof(other)) != 0 || other[0] == '\0') return;
        argv[count++] = other;
    }
    argv[count] = NULL;
    if (chosen->scope == ACTION_LEAVE || chosen->scope == ACTION_LEAVE_HEAD) (void)run_argv(app, argv);
    else palette_capture(app, chosen, argv);
}

static bool palette_final(int result) { return result == KT_PALETTE_CHOSEN || result == KT_PALETTE_CANCELLED; }

/* ---- the list ----------------------------------------------------------------- */

/* What the palette was opened over: the selection's name, and which keys apply. */
struct listing { struct app *app; const struct kt_binding *rows; uint32_t chain; char subject[512]; };

static void subject_work(const struct app *app, char *out, size_t size) {
    const struct head *h = selected_head((struct app *)app);
    if (app->marked_count) text_set(out, size, "the %zu marked head%s", app->marked_count, app->marked_count == 1U ? "" : "s");
    else if (app->run_row && app->workflows && app->workflow_run < app->workflows->run_count)
        text_set(out, size, "run %s", app->workflows->runs[app->workflow_run].name);
    else if (h) copy_text(out, size, h->branch);
}

static void subject_host(const struct app *app, char *out, size_t size) {
    struct host_row row;
    if (!hosts_selected_row(app, &row)) return;
    if (row.kind == HOST_ROW_MACHINE) copy_text(out, size, "this machine");
    else if (row.kind == HOST_ROW_HOST) copy_text(out, size, app->model.hosts[row.index].name);
    else if (row.kind == HOST_ROW_SETUP) copy_text(out, size, app->setup->records[row.index].name);
}

/* The name of what is selected where the user is; empty when nothing is. */
static void subject(struct app *app, char *out, size_t size) {
    char line[512];
    const struct inbox_entry *e = app->view == 9 ? inbox_selected(app) : NULL;
    out[0] = '\0';
    if (e) inbox_entry_title(app, e, out, size, line, sizeof(line));
    else if (app->view == 6) subject_host(app, out, size);
    else if (app->view == VIEW_DIFF && app->diff) copy_text(out, size, app->diff->branch);
    else if (app->view == VIEW_SETTINGS) settings_subject(app, out, size);
    else subject_work(app, out, size);
}

/* The detail with the selection's name for @; without a selection, a detail
 * that needs one says so. */
static void detail_of(const char *detail, const char *name, char *out, size_t size) {
    const char *at = strchr(detail, '@');
    if (!at) copy_text(out, size, detail);
    else if (!name[0]) copy_text(out, size, "Select a head first");
    else text_set(out, size, "%.*s%s%s", (int)(at - detail), detail, name, at + 1);
}

/* A key whose job depends on the selection says what it does now. */
static const char *title_of(const struct listing *l, const struct kt_binding *b) {
    if (b->action == KEY_HEAD_REMOVE && !strcmp(b->label, "interrupt")) return "Interrupt the remote agent";
    if (b->action == KEY_HEADS_OPEN) return !strcmp(b->label, "expand") ? "Show the run's heads" : !strcmp(b->label, "collapse") ? "Hide the run's heads" : NULL;
    if (b->action == KEY_INBOX_REPLY || b->action == KEY_INBOX_APPROVE || b->action == KEY_INBOX_REJECT)
        return inbox_action_title(l->app, (enum key_action)b->action);
    return key_words[b->action].title;
}

static bool applies(const struct listing *l, enum key_action action) { return (l->rows[action].scope & l->chain) != 0; }

static bool describe(void *context, const struct kt_binding *b, struct kt_command *out) {
    const struct listing *l = context;
    const struct palette_command *command = b->action < KEY_ACTIONS ? NULL : &palette_commands[b->action - KEY_ACTIONS];
    const char *title = command ? command->words.title : title_of(l, b), *detail;
    if (!title || (command && command->twin && applies(l, command->twin))) return false;
    detail = command ? command->words.detail : b->action == KEY_HEAD_REMOVE && !strcmp(b->label, "interrupt") ?
        "Sends Ctrl-C to @; its files stay" : key_words[b->action].detail;
    copy_text(out->title, sizeof(out->title), title);
    detail_of(detail, l->subject, out->detail, sizeof(out->detail));
    return true;
}

bool command_listed(enum key_action action) { return key_words[action].title != NULL; }

/* The CLI's names find the keys that do the same. */
static void command_sources(struct listing *l, struct kt_binding *rows, struct kt_binding *commands) {
    size_t i;
    memset(commands, 0, sizeof(commands[0]) * PALETTE_COMMANDS);
    for (i = 0; i < PALETTE_COMMANDS; i++) {
        const struct palette_command *c = &palette_commands[i];
        commands[i].name = c->name; commands[i].label = c->words.title;
        commands[i].action = KEY_ACTIONS + (uint32_t)i; commands[i].scope = 1U;
        if (c->twin) rows[c->twin].name = c->name;
    }
    rows[KEY_PALETTE].scope = 0;
    l->rows = rows;
}

void palette_open(struct app *app) {
    struct kt_binding commands[PALETTE_COMMANDS], rows[KEY_ACTIONS];
    struct listing l = {app, NULL, 0, ""};
    struct kt_help_source sources[2];
    struct kt_palette palette;
    struct kt_modal modal;
    const struct kt_binding *chosen;
    int room = (app->rows - 10) / 2;
    l.chain = key_applying(app, rows);
    command_sources(&l, rows, commands);
    subject(app, l.subject, sizeof(l.subject));
    sources[0] = (struct kt_help_source){rows, KEY_ACTIONS, l.chain};
    sources[1] = (struct kt_help_source){commands, PALETTE_COMMANDS, 1U};
    kt_palette_init(&palette, "Commands");
    palette.describe = describe; palette.context = &l;
    palette.rows = room < 3 ? 3 : room > 8 ? 8 : room;
    (void)kt_palette_set(&palette, sources, 2);
    modal = kt_palette_modal(&palette, PALETTE_DIALOG, app->cols - 4 < 76 ? app->cols - 4 : 76);
    if (dialog_run(app, &modal, palette_final) != KT_PALETTE_CHOSEN || !(chosen = kt_palette_chosen(&palette))) return;
    if (chosen->action < KEY_ACTIONS) key_perform(app, (enum key_action)chosen->action);
    else palette_command(app, &palette_commands[chosen->action - KEY_ACTIONS]);
}
