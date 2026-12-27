#include "internal.h"
/* The binding table: every command Hydra takes from the keyboard, its name
 * in the keys file, the scopes it is live in, its label (footer and help),
 * the help group it is listed under and the footer priority (higher stays
 * longer; negative: help only). Chords come from default_keys, written in the
 * syntax of that file. Rows follow enum key_action; footers list them in this
 * order. */
#define KEYS_FILE_LIMIT (64U * 1024U)

#define G_AGENT "While typing to an agent"
#define G_HEADS "Heads"
#define G_WORK "Work"
#define G_PLAN "Planning"
#define G_RUNS "Runs"
#define G_ALL "Everywhere"
#define G_STATS "Stats"
#define G_FILTER "Filter"
#define G_INBOX "Inbox"
#define G_REVIEW "Review"
#define G_HOSTS "Hosts"
#define G_SETUP "Setup"
#define G_ONBOARDING "Onboarding"
#define G_DIFF "Changes"
#define G_SETTINGS "Settings"
#define ROW(id, key_scope, key_name, text, key_group, rank) \
    [id] = {.name = key_name, .label = text, .action = id, .scope = key_scope, .group = key_group, .priority = rank}
#define T KEY_SCOPE_TERMINAL
static const struct kt_binding key_rows[KEY_ACTIONS] = {
    ROW(KEY_TERMINAL_LEAVE, T, "terminal.leave", "leave input", G_AGENT, -1),
    ROW(KEY_TERMINAL_CLOSE, T, "terminal.close", "close view", G_AGENT, -1),
    ROW(KEY_TERMINAL_NEXT, T, "terminal.next", "next agent", G_AGENT, -1),
    ROW(KEY_TERMINAL_RECONNECT, T, "terminal.reconnect", "reconnect", G_AGENT, -1),
    ROW(KEY_TERMINAL_HISTORY, T, "terminal.history", "scroll", G_AGENT, -1),
    ROW(KEY_TERMINAL_LIVE, T, "terminal.live", "live output", G_AGENT, -1),
    ROW(KEY_APP_QUIT, T, "app.quit", "quit", G_AGENT, -1),
    ROW(KEY_VIEW_STATISTICS, T, "view.statistics", "Stats", G_AGENT, -1),
    ROW(KEY_LAYOUT_CONVERSATION, T, "workspace.layout.conversation", "Details page", G_AGENT, -1),
    ROW(KEY_LAYOUT_PLAN, T, "workspace.layout.plan", "Plan page", G_AGENT, -1),
    ROW(KEY_LAYOUT_MONITOR, T, "workspace.layout.monitor", "Run page", G_AGENT, -1),
    ROW(KEY_WORKSPACE_ZOOM, T, "workspace.zoom", "zoom", G_AGENT, -1),
    ROW(KEY_WORKSPACE_SPLIT, T, "workspace.split", "two agents", G_AGENT, -1),
    ROW(KEY_TERMINAL_LITERAL, T, "terminal.literal", "send that key to the agent", G_AGENT, -1),
    ROW(KEY_SCREEN_WORK, T, "screen.work", "Work", G_AGENT, -1),
    ROW(KEY_SCREEN_INBOX, T, "screen.inbox", "Inbox", G_AGENT, -1),
    ROW(KEY_SCREEN_HOSTS, T, "screen.hosts", "Hosts", G_AGENT, -1),
    ROW(KEY_SCREEN_STATS, T, "screen.stats", "Stats", G_AGENT, -1),
    ROW(KEY_SCREEN_SETTINGS, T, "screen.settings", "Settings", G_AGENT, -1),

    ROW(KEY_RESULT_UP, KEY_SCOPE_RESULT, "output.up", "scroll", "Output", 5),
    ROW(KEY_RESULT_DOWN, KEY_SCOPE_RESULT, "output.down", "scroll", "Output", 5),
    ROW(KEY_RESULT_PAGE_UP, KEY_SCOPE_RESULT, "output.page-up", "page", "Output", 3),
    ROW(KEY_RESULT_PAGE_DOWN, KEY_SCOPE_RESULT, "output.page-down", "page", "Output", 3),
    ROW(KEY_RESULT_CLOSE, KEY_SCOPE_RESULT, "output.close", "close", "Output", 9),
    /* q closes the viewer like Esc; Hydra never quits from inside it. The
     * name stays so keys files of earlier versions still load. */
    ROW(KEY_RESULT_QUIT, KEY_SCOPE_RESULT, "output.quit", "close", "Output", 8),
    ROW(KEY_HELP_UP, KEY_SCOPE_HELP, "help.up", "scroll", "Help", 5),
    ROW(KEY_HELP_DOWN, KEY_SCOPE_HELP, "help.down", "scroll", "Help", 5),
    ROW(KEY_HELP_PAGE_UP, KEY_SCOPE_HELP, "help.page-up", "page", "Help", 3),
    ROW(KEY_HELP_PAGE_DOWN, KEY_SCOPE_HELP, "help.page-down", "page", "Help", 3),
    ROW(KEY_HELP_CLOSE, KEY_SCOPE_HELP, "help.close", "close help", "Help", 9),

    ROW(KEY_REVIEW_UP, KEY_SCOPE_REVIEW, "review.up", "scroll", G_REVIEW, 9),
    ROW(KEY_REVIEW_DOWN, KEY_SCOPE_REVIEW, "review.down", "scroll", G_REVIEW, 9),
    ROW(KEY_REVIEW_PAGE_DOWN, KEY_SCOPE_REVIEW, "review.page-down", "page", G_REVIEW, 7),
    ROW(KEY_REVIEW_PAGE_UP, KEY_SCOPE_REVIEW, "review.page-up", "page", G_REVIEW, 7),
    ROW(KEY_REVIEW_TOP, KEY_SCOPE_REVIEW, "review.top", "top/end", G_REVIEW, -1),
    ROW(KEY_REVIEW_END, KEY_SCOPE_REVIEW, "review.end", "top/end", G_REVIEW, -1),
    ROW(KEY_REVIEW_NEXT_SECTION, KEY_SCOPE_REVIEW, "review.next-section", "section", G_REVIEW, 6),
    ROW(KEY_REVIEW_PREVIOUS_SECTION, KEY_SCOPE_REVIEW, "review.previous-section", "section", G_REVIEW, 6),
    ROW(KEY_REVIEW_OPEN, KEY_SCOPE_REVIEW, "review.open", "open reference", G_REVIEW, 6),
    ROW(KEY_REVIEW_REFERENCE, KEY_SCOPE_REVIEW, "review.reference", "add reference", G_REVIEW, 5),
    ROW(KEY_REVIEW_LOG, KEY_SCOPE_REVIEW, "review.log", "full log", G_REVIEW, 6),
    ROW(KEY_REVIEW_RELOAD, KEY_SCOPE_REVIEW, "review.reload", "read again", G_REVIEW, -1),

    ROW(KEY_INBOX_UP, KEY_SCOPE_INBOX, "inbox.up", "select", G_INBOX, 9),
    ROW(KEY_INBOX_DOWN, KEY_SCOPE_INBOX, "inbox.down", "select", G_INBOX, 9),
    ROW(KEY_INBOX_OPEN, KEY_SCOPE_INBOX, "inbox.open", "open", G_INBOX, 8),
    ROW(KEY_INBOX_APPROVE, KEY_SCOPE_INBOX, "inbox.approve", "approve", G_INBOX, 8),
    ROW(KEY_INBOX_REJECT, KEY_SCOPE_INBOX, "inbox.reject", "reject", G_INBOX, 8),
    ROW(KEY_INBOX_REPLY, KEY_SCOPE_INBOX, "inbox.reply", "reply", G_INBOX, 8),
    ROW(KEY_INBOX_REVIEW, KEY_SCOPE_INBOX, "inbox.review", "review", G_INBOX, 7),
    ROW(KEY_INBOX_SEEN, KEY_SCOPE_INBOX, "inbox.seen", "seen", G_INBOX, 7),
    ROW(KEY_INBOX_RESUME, KEY_SCOPE_INBOX, "inbox.resume", "resume", G_INBOX, 7),
    ROW(KEY_INBOX_RETURN, KEY_SCOPE_INBOX, "inbox.return", "request changes", G_INBOX, 6),
    ROW(KEY_INBOX_LAND, KEY_SCOPE_INBOX, "inbox.land", "land", G_INBOX, 6),
    ROW(KEY_INBOX_GOTO, KEY_SCOPE_INBOX, "inbox.goto", "open in Work", G_INBOX, 5),
    ROW(KEY_INBOX_CHECK, KEY_SCOPE_INBOX, "inbox.check", "run check", G_INBOX, 7),
    ROW(KEY_INBOX_REMOVE, KEY_SCOPE_INBOX, "inbox.remove", "remove", G_INBOX, 6),
    ROW(KEY_INBOX_PANE, KEY_SCOPE_INBOX | KEY_SCOPE_REVIEW, "inbox.pane", "pane", G_INBOX, 3),
    ROW(KEY_INBOX_PANE_BACK, KEY_SCOPE_INBOX | KEY_SCOPE_REVIEW, "inbox.pane-previous", "pane", G_INBOX, 3),
    ROW(KEY_INBOX_PAGE_PREVIOUS, KEY_SCOPE_INBOX_PAGES, "inbox.page-previous", "page", G_INBOX, 3),
    ROW(KEY_INBOX_PAGE_NEXT, KEY_SCOPE_INBOX_PAGES, "inbox.page-next", "page", G_INBOX, 3),

    ROW(KEY_STATS_UP, KEY_SCOPE_STATISTICS, "statistics.up", "select", G_STATS, 9),
    ROW(KEY_STATS_DOWN, KEY_SCOPE_STATISTICS, "statistics.down", "select", G_STATS, 9),
    ROW(KEY_STATS_OPEN, KEY_SCOPE_STATISTICS, "statistics.open", "evidence", G_STATS, 8),
    ROW(KEY_STATS_PAGE_PREVIOUS, KEY_SCOPE_STATISTICS, "statistics.page-previous", "sessions/runs", G_STATS, 7),
    ROW(KEY_STATS_PAGE_NEXT, KEY_SCOPE_STATISTICS, "statistics.page-next", "sessions/runs", G_STATS, 7),
    ROW(KEY_STATS_RANGE, KEY_SCOPE_STATISTICS, "statistics.range", "range", G_STATS, 6),
    ROW(KEY_STATS_FILTER, KEY_SCOPE_STATISTICS, "statistics.filter", "filter", G_STATS, 5),
    ROW(KEY_STATS_GRAPH, KEY_SCOPE_STATISTICS, "statistics.graph", "graph", G_STATS, 5),
    ROW(KEY_STATS_PANE, KEY_SCOPE_STATISTICS, "statistics.pane", "pane", G_STATS, 4),
    ROW(KEY_STATS_WORKFLOW, KEY_SCOPE_STATISTICS, "statistics.workflow", "workflow", G_STATS, 4),
    ROW(KEY_STATS_METRIC, KEY_SCOPE_STATISTICS, "statistics.metric", "metric", G_STATS, 4),
    ROW(KEY_STATS_COHORTS, KEY_SCOPE_STATISTICS, "statistics.cohorts", "cohorts", G_STATS, 3),
    ROW(KEY_STATS_LOCATION, KEY_SCOPE_STATISTICS, "statistics.location", "location", G_STATS, 3),
    ROW(KEY_STATS_ATTENTION, KEY_SCOPE_STATISTICS, "statistics.attention", "needs you only", G_STATS, 2),
    ROW(KEY_STATS_RESET, KEY_SCOPE_STATISTICS, "statistics.reset", "reset filters", G_STATS, 2),
    ROW(KEY_STATS_FILTER_UP, KEY_SCOPE_STATS_FILTER, "statistics.filter-up", "select", G_FILTER, 5),
    ROW(KEY_STATS_FILTER_DOWN, KEY_SCOPE_STATS_FILTER, "statistics.filter-down", "select", G_FILTER, 5),
    ROW(KEY_STATS_FILTER_KEEP, KEY_SCOPE_STATS_FILTER, "statistics.filter-keep", "keep filter", G_FILTER, 9),
    ROW(KEY_STATS_FILTER_CLEAR, KEY_SCOPE_STATS_FILTER, "statistics.filter-clear", "clear filter", G_FILTER, 8),

    ROW(KEY_HOSTS_UP, KEY_SCOPE_HOSTS, "hosts.up", "select", G_HOSTS, 9),
    ROW(KEY_HOSTS_DOWN, KEY_SCOPE_HOSTS, "hosts.down", "select", G_HOSTS, 9),
    ROW(KEY_HOSTS_OPEN, KEY_SCOPE_HOSTS, "hosts.open", "open", G_HOSTS, 8),
    ROW(KEY_HOSTS_ADD, KEY_SCOPE_HOSTS, "hosts.add", "add host", G_HOSTS, 7),
    ROW(KEY_HOSTS_EDIT, KEY_SCOPE_HOSTS | KEY_SCOPE_HOSTS_SETUP, "hosts.edit", "edit", G_HOSTS, 6),
    ROW(KEY_HOSTS_REMOVE, KEY_SCOPE_HOSTS | KEY_SCOPE_HOSTS_SETUP, "hosts.remove", "remove", G_HOSTS, 6),
    ROW(KEY_HOSTS_RETRY, KEY_SCOPE_HOSTS, "hosts.retry", "observe again", G_HOSTS, 5),
    ROW(KEY_HOSTS_ONBOARDING, KEY_SCOPE_HOSTS, "hosts.onboarding", "onboarding", G_HOSTS, 2),
    ROW(KEY_HOSTS_FILTER, KEY_SCOPE_HOSTS, "hosts.filter", "filter", G_HOSTS, 4),
    ROW(KEY_HOSTS_PANE, KEY_SCOPE_HOSTS_PANES, "hosts.pane", "pane", G_HOSTS, 3),
    ROW(KEY_HOSTS_PANE_BACK, KEY_SCOPE_HOSTS_PANES, "hosts.pane-previous", "pane", G_HOSTS, 3),
    ROW(KEY_HOSTS_PAGE_PREVIOUS, KEY_SCOPE_HOSTS_PANES, "hosts.page-previous", "page", G_HOSTS, 2),
    ROW(KEY_HOSTS_PAGE_NEXT, KEY_SCOPE_HOSTS_PANES, "hosts.page-next", "page", G_HOSTS, 2),
    ROW(KEY_SETUP_UP, KEY_SCOPE_HOSTS_SETUP, "setup.up", "select", G_SETUP, 9),
    ROW(KEY_SETUP_DOWN, KEY_SCOPE_HOSTS_SETUP, "setup.down", "select", G_SETUP, 9),
    ROW(KEY_SETUP_PAGE_UP, KEY_SCOPE_HOSTS_SETUP, "setup.page-up", "page up/down", G_SETUP, -1),
    ROW(KEY_SETUP_PAGE_DOWN, KEY_SCOPE_HOSTS_SETUP, "setup.page-down", "page up/down", G_SETUP, -1),
    ROW(KEY_SETUP_CONTINUE, KEY_SCOPE_HOSTS_SETUP, "setup.continue", "continue", G_SETUP, 9),
    ROW(KEY_SETUP_CANCEL, KEY_SCOPE_HOSTS_SETUP, "setup.cancel", "cancel step", G_SETUP, 8),
    ROW(KEY_SETUP_BACKGROUND, KEY_SCOPE_HOSTS_SETUP, "setup.background", "background", G_SETUP, 8),
    ROW(KEY_SETUP_DETAILS, KEY_SCOPE_HOSTS_SETUP, "setup.details", "details", G_SETUP, 7),
#define O KEY_SCOPE_ONBOARDING
#define OP KEY_SCOPE_ONBOARDING_PAGE
    ROW(KEY_ONB_UP, O, "onboarding.up", "select", G_ONBOARDING, 9),
    ROW(KEY_ONB_DOWN, O, "onboarding.down", "select", G_ONBOARDING, 9),
    ROW(KEY_ONB_PAGE_UP, O, "onboarding.page-up", "page up/down", G_ONBOARDING, -1),
    ROW(KEY_ONB_PAGE_DOWN, O, "onboarding.page-down", "page up/down", G_ONBOARDING, -1),
    ROW(KEY_ONB_OPEN, O, "onboarding.open", "detail", G_ONBOARDING, 8),
    ROW(KEY_ONB_FIND, O, "onboarding.find", "find", G_ONBOARDING, 7),
    ROW(KEY_ONB_QUALIFY, O, "onboarding.qualify", "qualify", G_ONBOARDING, 7),
    ROW(KEY_ONB_REVIEW, O, "onboarding.review", "review", G_ONBOARDING, 7),
    ROW(KEY_ONB_INTENT, O, "onboarding.intent", "intent", G_ONBOARDING, 6),
    ROW(KEY_ONB_CHANGES, O, "onboarding.changes", "changes", G_ONBOARDING, 5),
    ROW(KEY_ONB_STATE, O, "onboarding.state", "state filter", G_ONBOARDING, 4),
    ROW(KEY_ONB_SOURCE, O, "onboarding.source", "source filter", G_ONBOARDING, 3),
    ROW(KEY_ONB_PLATFORM, O, "onboarding.platform", "platform filter", G_ONBOARDING, 3),
    ROW(KEY_ONB_LABEL, O, "onboarding.label", "label filter", G_ONBOARDING, 3),
    ROW(KEY_ONB_SEARCH, O, "onboarding.search", "search", G_ONBOARDING, 4),
    ROW(KEY_ONB_CLEAR, O, "onboarding.clear", "clear filters", G_ONBOARDING, 3),
    ROW(KEY_ONB_EXPORT, O, "onboarding.export", "open export", G_ONBOARDING, 2),
    ROW(KEY_ONB_RELOAD, O, "onboarding.reload", "read again", G_ONBOARDING, 2),
    ROW(KEY_ONB_PAGE_PREVIOUS, O, "onboarding.page-previous", "page", G_ONBOARDING, 2),
    ROW(KEY_ONB_PAGE_NEXT, O, "onboarding.page-next", "page", G_ONBOARDING, 2),
    ROW(KEY_ONB_SCROLL_UP, OP, "onboarding.scroll-up", "scroll", G_ONBOARDING, 6),
    ROW(KEY_ONB_SCROLL_DOWN, OP, "onboarding.scroll-down", "scroll", G_ONBOARDING, 6),
    ROW(KEY_ONB_SCROLL_PAGE_UP, OP, "onboarding.scroll-page-up", "page", G_ONBOARDING, 3),
    ROW(KEY_ONB_SCROLL_PAGE_DOWN, OP, "onboarding.scroll-page-down", "page", G_ONBOARDING, 3),
    ROW(KEY_ONB_CONTINUE, OP, "onboarding.continue", "back to the list", G_ONBOARDING, 8),
    ROW(KEY_ONB_APPLY, KEY_SCOPE_ONBOARDING_INTENT, "onboarding.apply", "apply", G_ONBOARDING, 9),
    ROW(KEY_ONB_STATUS, KEY_SCOPE_ONBOARDING_INTENT, "onboarding.status", "refresh status", G_ONBOARDING, 7),
    ROW(KEY_ONB_CANCEL, KEY_SCOPE_ONBOARDING_RUNNING, "onboarding.cancel", "cancel", G_ONBOARDING, 9),
    ROW(KEY_ONB_BACKGROUND, KEY_SCOPE_ONBOARDING_RUNNING, "onboarding.background", "back to Hosts", G_ONBOARDING, 8),
    ROW(KEY_ONB_FIELD_NEXT, KEY_SCOPE_ONBOARDING_FORM, "onboarding.field-next", "field", G_ONBOARDING, 7),
    ROW(KEY_ONB_FIELD_PREVIOUS, KEY_SCOPE_ONBOARDING_FORM, "onboarding.field-previous", "field", G_ONBOARDING, 7),
    ROW(KEY_ONB_SUBMIT, KEY_SCOPE_ONBOARDING_FORM, "onboarding.submit", "next field", G_ONBOARDING, 9),
    ROW(KEY_ONB_FORM_BACK, KEY_SCOPE_ONBOARDING_FORM, "onboarding.form-back", "back", G_ONBOARDING, 8),
#undef O
#undef OP
#define D KEY_SCOPE_DIFF
    ROW(KEY_DIFF_UP, D, "diff.up", "line", G_DIFF, 9),
    ROW(KEY_DIFF_DOWN, D, "diff.down", "line", G_DIFF, 9),
    ROW(KEY_DIFF_PAGE_UP, D, "diff.page-up", "page up/down", G_DIFF, -1),
    ROW(KEY_DIFF_PAGE_DOWN, D, "diff.page-down", "page up/down", G_DIFF, -1),
    ROW(KEY_DIFF_CHANGE_NEXT, D, "diff.change-next", "change", G_DIFF, 8),
    ROW(KEY_DIFF_CHANGE_PREVIOUS, D, "diff.change-previous", "change", G_DIFF, 8),
    ROW(KEY_DIFF_FILE_NEXT, D, "diff.file-next", "file", G_DIFF, 6),
    ROW(KEY_DIFF_FILE_PREVIOUS, D, "diff.file-previous", "file", G_DIFF, 6),
    ROW(KEY_DIFF_NOTE, D, "diff.note", "note", G_DIFF, 9),
    ROW(KEY_DIFF_NOTE_REMOVE, D, "diff.note-remove", "remove note", G_DIFF, 7),
    ROW(KEY_DIFF_SEND, D, "diff.send", "send notes to the agent", G_DIFF, 9),
    ROW(KEY_DIFF_SEEN, D, "diff.seen", "seen", G_DIFF, 7),
    ROW(KEY_DIFF_LAND, D, "diff.land", "land", G_DIFF, 6),
    ROW(KEY_DIFF_TALK, D, "diff.talk", "talk", G_DIFF, 5),
    ROW(KEY_DIFF_NOTE_KEEP, KEY_SCOPE_DIFF_NOTE, "diff.note-keep", "keep the note", G_DIFF, 9),
    ROW(KEY_DIFF_NOTE_LINE, KEY_SCOPE_DIFF_NOTE, "diff.note-line", "new line", G_DIFF, 8),
    ROW(KEY_DIFF_NOTE_CANCEL, KEY_SCOPE_DIFF_NOTE, "diff.note-cancel", "cancel", G_DIFF, 9),
#undef D

    ROW(KEY_SETTINGS_UP, KEY_SCOPE_SETTINGS, "settings.up", "select", G_SETTINGS, 9),
    ROW(KEY_SETTINGS_DOWN, KEY_SCOPE_SETTINGS, "settings.down", "select", G_SETTINGS, 9),
    ROW(KEY_SETTINGS_PAGE_UP, KEY_SCOPE_SETTINGS, "settings.page-up", "page up/down", G_SETTINGS, -1),
    ROW(KEY_SETTINGS_PAGE_DOWN, KEY_SCOPE_SETTINGS, "settings.page-down", "page up/down", G_SETTINGS, -1),
    ROW(KEY_SETTINGS_CHANGE, KEY_SCOPE_SETTINGS, "settings.change", "change", G_SETTINGS, 10),

    ROW(KEY_HEADS_UP, KEY_SCOPE_WORK_LIST, "heads.up", "select", G_HEADS, 9),
    ROW(KEY_HEADS_DOWN, KEY_SCOPE_WORK_LIST, "heads.down", "select", G_HEADS, 9),
    ROW(KEY_HEADS_OPEN, KEY_SCOPE_WORK_LIST, "heads.open", "talk", G_HEADS, 9),
    ROW(KEY_HEADS_TALK, KEY_SCOPE_WORK, "heads.talk", "talk", G_HEADS, 9),
    ROW(KEY_HEADS_COLLAPSE, KEY_SCOPE_WORK_LIST, "heads.collapse", "collapse/expand", G_HEADS, 6),
    ROW(KEY_HEADS_EXPAND, KEY_SCOPE_WORK_LIST, "heads.expand", "collapse/expand", G_HEADS, 6),
    ROW(KEY_WS_UP, KEY_SCOPE_WORK_VIEWPORT, "workspace.up", "scroll", G_WORK, 6),
    ROW(KEY_WS_DOWN, KEY_SCOPE_WORK_VIEWPORT, "workspace.down", "scroll", G_WORK, 6),
    ROW(KEY_HEADS_PAGE_UP, KEY_SCOPE_WORK_VIEWPORT, "heads.page-up", "page up/down", G_WORK, -1),
    ROW(KEY_HEADS_PAGE_DOWN, KEY_SCOPE_WORK_VIEWPORT, "heads.page-down", "page up/down", G_WORK, -1),
    ROW(KEY_WS_OPEN, KEY_SCOPE_WORK_CONVERSATION, "workspace.open", "talk", G_WORK, 9),
    ROW(KEY_FLOW_UP, KEY_SCOPE_WORK_RUN, "workflows.up", "step", G_RUNS, 9),
    ROW(KEY_FLOW_DOWN, KEY_SCOPE_WORK_RUN, "workflows.down", "step", G_RUNS, 9),
    ROW(KEY_FLOW_OPEN, KEY_SCOPE_WORK_RUN, "workflows.open", "conversation", G_RUNS, 8),
    ROW(KEY_FLOW_PAGE_UP, KEY_SCOPE_WORK_RUN, "workflows.page-up", "evidence page", G_RUNS, -1),
    ROW(KEY_FLOW_PAGE_DOWN, KEY_SCOPE_WORK_RUN, "workflows.page-down", "evidence page", G_RUNS, -1),
    ROW(KEY_PLAN_PROPOSAL, KEY_SCOPE_WORK_PLAN, "plan.proposal", "review proposal", G_PLAN, 7),
    ROW(KEY_PLAN_VALIDATE, KEY_SCOPE_WORK_PLAN, "plan.validate", "validate", G_PLAN, 6),
    ROW(KEY_PLAN_RETURN, KEY_SCOPE_WORK_PLAN, "plan.return", "request changes", G_PLAN, 8),
    ROW(KEY_PLAN_EXECUTE, KEY_SCOPE_WORK_PLAN, "plan.execute", "approve", G_PLAN, 9),
    ROW(KEY_PLAN_LAND, KEY_SCOPE_WORK_PLAN, "plan.land", "land worker", G_PLAN, 8),
    ROW(KEY_PLAN_REVIEW, KEY_SCOPE_WORK_PLAN, "plan.review", "result review", G_PLAN, 5),
    ROW(KEY_PLAN_STATUS, KEY_SCOPE_WORK_PLAN, "plan.status", "run status", G_PLAN, 4),
    ROW(KEY_EPIC_UP, KEY_SCOPE_WORK_EPIC, "epic.up", "part", G_PLAN, 9),
    ROW(KEY_EPIC_DOWN, KEY_SCOPE_WORK_EPIC, "epic.down", "part", G_PLAN, 9),
    ROW(KEY_EPIC_OPEN, KEY_SCOPE_WORK_EPIC, "epic.open", "open part", G_PLAN, 8),
    ROW(KEY_EPIC_APPROVE, KEY_SCOPE_WORK_EPIC, "epic.approve", "approve epic", G_PLAN, 9),
    ROW(KEY_EPIC_READ, KEY_SCOPE_WORK_EPIC, "epic.read", "read plans", G_PLAN, 6),
    ROW(KEY_EPIC_LAND, KEY_SCOPE_WORK_EPIC, "epic.land", "land epic", G_PLAN, 9),
    ROW(KEY_EPIC_RETRY, KEY_SCOPE_WORK_EPIC, "epic.retry", "try part again", G_PLAN, 7),
    ROW(KEY_EPIC_PAUSE, KEY_SCOPE_WORK_EPIC, "epic.pause", "pause/go on", G_PLAN, 5),
    ROW(KEY_RUN_APPROVE, KEY_SCOPE_WORK, "run.approve", "approve", G_RUNS, 8),
    ROW(KEY_RUN_REJECT, KEY_SCOPE_WORK, "run.reject", "reject", G_RUNS, 8),
    ROW(KEY_RUN_RESUME, KEY_SCOPE_WORK, "run.resume", "resume", G_RUNS, 7),
    ROW(KEY_RUN_CANCEL, KEY_SCOPE_WORK, "run.cancel", "cancel", G_RUNS, 7),
    ROW(KEY_HEAD_REMOVE, KEY_SCOPE_WORK_LIST, "head.remove", "remove", G_HEADS, 8),
    ROW(KEY_HEAD_MARK, KEY_SCOPE_WORK_LIST, "head.mark", "mark", G_HEADS, -1),
    ROW(KEY_HEAD_MARK_ALL, KEY_SCOPE_WORK_LIST, "head.mark-all", "mark all", G_HEADS, -1),
    ROW(KEY_HEAD_GROUP, KEY_SCOPE_WORK_LIST, "head.group", "group marked", G_HEADS, 5),
    ROW(KEY_TASK_NEW, KEY_SCOPE_WORK, "task.new", "new task", G_WORK, 7),
    ROW(KEY_HEADS_SEARCH, KEY_SCOPE_WORK_LIST, "heads.search", "filter", G_HEADS, 6),
    ROW(KEY_HEADS_LOCATION, KEY_SCOPE_WORK_LIST, "heads.location", "location", G_HEADS, 4),
    ROW(KEY_HEADS_RETRY, KEY_SCOPE_WORK_LIST, "heads.retry", "observe host again", G_HEADS, 3),
    ROW(KEY_HEAD_DIFF, KEY_SCOPE_WORK, "head.diff", "diff", G_HEADS, 7),
    ROW(KEY_HEAD_TECHNICAL, KEY_SCOPE_WORK, "head.technical", "technical", G_WORK, -1),
    ROW(KEY_WS_PANE_NEXT, KEY_SCOPE_WORK, "workspace.pane-next", "pane", G_WORK, 5),
    ROW(KEY_WS_PANE_PREVIOUS, KEY_SCOPE_WORK, "workspace.pane-previous", "pane", G_WORK, 5),
    ROW(KEY_WORK_PAGE_PREVIOUS, KEY_SCOPE_WORK, "work.page-previous", "page", G_WORK, 4),
    ROW(KEY_WORK_PAGE_NEXT, KEY_SCOPE_WORK, "work.page-next", "page", G_WORK, 4),
    ROW(KEY_WS_ZOOM, KEY_SCOPE_WORK, "workspace.zoom-pane", "zoom", G_WORK, -1),
    ROW(KEY_WS_SPLIT, KEY_SCOPE_WORK, "workspace.two-agents", "two agents", G_WORK, -1),

    ROW(KEY_VIEWS_LEFT, KEY_SCOPE_VIEW_ARROWS, "views.left", "previous/next view", G_ALL, -1),
    ROW(KEY_VIEWS_RIGHT, KEY_SCOPE_VIEW_ARROWS, "views.right", "previous/next view", G_ALL, -1),

    ROW(KEY_VIEW_1, KEY_SCOPE_GLOBAL, "view.1", "Work", G_ALL, -1),
    ROW(KEY_VIEW_2, KEY_SCOPE_GLOBAL, "view.2", "Inbox", G_ALL, -1),
    ROW(KEY_VIEW_3, KEY_SCOPE_GLOBAL, "view.3", "Hosts", G_ALL, -1),
    ROW(KEY_VIEW_4, KEY_SCOPE_GLOBAL, "view.4", "Stats", G_ALL, -1),
    ROW(KEY_VIEW_5, KEY_SCOPE_GLOBAL, "view.settings", "Settings", G_ALL, -1),
    ROW(KEY_THEME, KEY_SCOPE_JUMPS, "app.theme", "theme", G_ALL, -1),
    ROW(KEY_PALETTE, KEY_SCOPE_GLOBAL, "app.actions", "commands", G_ALL, 3),
    ROW(KEY_REFRESH, KEY_SCOPE_GLOBAL, "app.refresh", "refresh", G_ALL, -1),
    ROW(KEY_BACK, KEY_SCOPE_GLOBAL, "app.back", "back", G_ALL, 1),
    ROW(KEY_HELP, KEY_SCOPE_GLOBAL, "app.help", "help", G_ALL, 100),
    ROW(KEY_QUIT, KEY_SCOPE_GLOBAL, "app.exit", "quit", G_ALL, 100),
};
#undef T

/* Which mode a row belongs to: both, or the local control centre only (the
 * fleet entry's statistics are the hosts' own). Local and remote work share
 * every other key: a (heads.talk) attaches to remote heads too, x
 * (head.remove) interrupts a selected remote head. */
enum { MODE_BOTH, MODE_LOCAL };
static const unsigned char key_modes[KEY_ACTIONS] = {
    [KEY_INBOX_RETURN] = MODE_LOCAL, [KEY_INBOX_REMOVE] = MODE_LOCAL, [KEY_INBOX_LAND] = MODE_LOCAL,
    [KEY_INBOX_CHECK] = MODE_LOCAL, [KEY_INBOX_REPLY] = MODE_LOCAL,
    [KEY_STATS_PAGE_PREVIOUS] = MODE_LOCAL, [KEY_STATS_PAGE_NEXT] = MODE_LOCAL, [KEY_STATS_GRAPH] = MODE_LOCAL,
    [KEY_STATS_RANGE] = MODE_LOCAL, [KEY_STATS_METRIC] = MODE_LOCAL, [KEY_STATS_WORKFLOW] = MODE_LOCAL,
    [KEY_STATS_COHORTS] = MODE_LOCAL, [KEY_STATS_LOCATION] = MODE_LOCAL,
    [KEY_PLAN_PROPOSAL] = MODE_LOCAL, [KEY_PLAN_VALIDATE] = MODE_LOCAL, [KEY_PLAN_RETURN] = MODE_LOCAL,
    [KEY_PLAN_EXECUTE] = MODE_LOCAL, [KEY_PLAN_LAND] = MODE_LOCAL, [KEY_PLAN_REVIEW] = MODE_LOCAL,
    [KEY_PLAN_STATUS] = MODE_LOCAL,
    [KEY_EPIC_UP] = MODE_LOCAL, [KEY_EPIC_DOWN] = MODE_LOCAL, [KEY_EPIC_OPEN] = MODE_LOCAL, [KEY_EPIC_APPROVE] = MODE_LOCAL,
    [KEY_EPIC_READ] = MODE_LOCAL, [KEY_EPIC_LAND] = MODE_LOCAL, [KEY_EPIC_RETRY] = MODE_LOCAL, [KEY_EPIC_PAUSE] = MODE_LOCAL,
};

/* The action names of earlier releases that are gone, and the action that
 * does the job now (NULL: nothing does). A keys file that names one is told
 * so (retired_lines); the names bind nothing. */
static const struct { const char *name, *now; } retired_keys[] = {
    {"view.workspace", "view.1"}, {"view.attention", "view.2"}, {"view.hosts", "view.3"}, {"view.stats", "view.4"},
    {"statistics.page", "statistics.page-previous and statistics.page-next"},
    {"statistics.workflow-previous", "statistics.workflow"}, {"statistics.workflow-next", "statistics.workflow"},
    {"statistics.find", "statistics.filter"}, {"statistics.refresh", "app.refresh"},
    {"workspace.collapse", "heads.collapse"}, {"workspace.expand", "heads.expand"},
    {"workspace.talk", "heads.talk"}, {"workspace.attach", "heads.talk"}, {"heads.attach", "heads.talk"},
    {"workspace.conversation", "work.page-previous and work.page-next"},
    {"workspace.plan", "work.page-previous and work.page-next"},
    {"workspace.monitor", "work.page-previous and work.page-next"},
    {"monitor.previous-run", "heads.up and heads.down"}, {"monitor.next-run", "heads.up and heads.down"},
    {"workflows.previous-run", "heads.up and heads.down"}, {"workflows.next-run", "heads.up and heads.down"},
    {"workflows.pan-left", NULL}, {"workflows.pan-right", NULL}, {"workflows.pan-up", NULL}, {"workflows.pan-down", NULL},
    {"workflows.follow", "workflows.open"},
    {"heads.interrupt", "head.remove"}, {"heads.coordination", "work.page-previous and work.page-next"},
    {"head.output", NULL},
    {"remote.approve", "run.approve"}, {"remote.reject", "run.reject"},
    {"remote.resume", "run.resume"}, {"remote.cancel", "run.cancel"},
    {"views.next", "workspace.pane-next"}, {"views.previous", "workspace.pane-previous"},
    {"view.5", NULL}, {"view.6", NULL}, {"view.7", NULL}, {"view.8", NULL}, {"view.9", NULL},
    {"view.cycle", "view.1 to view.4"}, {"view.overview", "work.page-previous and work.page-next"},
    {"view.workflows", "work.page-previous and work.page-next"},
};

/* Ctrl-] alone leaves agent input; every other agent-layer command follows
 * Ctrl-\. Neither is tmux's prefix, so the tmux an agent runs in keeps its
 * own, and the terminal.literal chords send either key on to the agent. */
static const char default_keys[] =
    "terminal.leave = ctrl+], ctrl+\\ tab\n"
    "terminal.close = ctrl+\\ x\n"
    "terminal.next = ctrl+\\ n\n"
    "terminal.reconnect = ctrl+\\ r\n"
    "terminal.history = ctrl+\\ [\n"
    "terminal.live = ctrl+\\ ]\n"
    "app.quit = ctrl+\\ q\n"
    "view.statistics = ctrl+\\ D\n"
    "workspace.layout.conversation = ctrl+\\ A\n"
    "workspace.layout.plan = ctrl+\\ B\n"
    "workspace.layout.monitor = ctrl+\\ C\n"
    "workspace.zoom = ctrl+\\ z\n"
    "workspace.split = ctrl+\\ S\n"
    "terminal.literal = ctrl+\\ ctrl+\\, ctrl+\\ ctrl+]\n"
    "screen.work = ctrl+\\ 1\nscreen.inbox = ctrl+\\ 2\nscreen.hosts = ctrl+\\ 3\nscreen.stats = ctrl+\\ 4\nscreen.settings = ctrl+\\ 5\n"
    "output.up = up, k\noutput.down = down, j\noutput.page-up = pgup\noutput.page-down = pgdn\n"
    "output.close = enter, esc\noutput.quit = q\n"
    "help.up = up, k\nhelp.down = down, j\nhelp.page-up = pgup, b\nhelp.page-down = pgdn, space\nhelp.close = ?, esc\n"
    "review.up = up, k\nreview.down = down, j\nreview.page-down = space, pgdn\nreview.page-up = b, pgup\n"
    "review.top = g\nreview.end = G\nreview.next-section = n\nreview.previous-section = N\n"
    "review.open = enter\nreview.reference = +\nreview.log = L\nreview.reload = r\n"
    "inbox.up = up, k\ninbox.down = down, j\ninbox.open = enter\ninbox.approve = Y\ninbox.reject = N\n"
    "inbox.reply = a\ninbox.review = r\ninbox.seen = s\ninbox.resume = R\ninbox.return = F\ninbox.land = L\ninbox.goto = o\n"
    "inbox.check = c\ninbox.remove = x\ninbox.pane = tab\ninbox.pane-previous = shift+tab\n"
    "inbox.page-previous = [\ninbox.page-next = ]\n"
    "statistics.up = up, k\nstatistics.down = down, j\nstatistics.open = enter\n"
    "statistics.page-previous = [\nstatistics.page-next = ]\nstatistics.range = T\nstatistics.filter = /\n"
    "statistics.graph = g\nstatistics.pane = tab, shift+tab\nstatistics.workflow = w\nstatistics.metric = M\n"
    "statistics.cohorts = C\nstatistics.location = L\nstatistics.attention = !\nstatistics.reset = 0\n"
    "statistics.filter-up = up\nstatistics.filter-down = down\nstatistics.filter-keep = enter\n"
    "statistics.filter-clear = esc\n"
    "hosts.up = up, k\nhosts.down = down, j\nhosts.open = enter\nhosts.add = A\nhosts.edit = e\nhosts.remove = x\n"
    "hosts.retry = r\nhosts.onboarding = O\nhosts.filter = /\nhosts.pane = tab\nhosts.pane-previous = shift+tab\n"
    "hosts.page-previous = [\nhosts.page-next = ]\n"
    "setup.up = up, k\nsetup.down = down, j\nsetup.page-up = pgup\nsetup.page-down = pgdn\nsetup.continue = enter\n"
    "setup.cancel = c\nsetup.background = b\nsetup.details = d\n"
    "heads.up = up, k\nheads.down = down, j\nheads.open = enter\nheads.talk = a\n"
    "heads.collapse = left, h\nheads.expand = right, l\n"
    "workspace.up = up, k\nworkspace.down = down, j\nheads.page-up = pgup\nheads.page-down = pgdn, space\n"
    "workspace.open = enter\n"
    "workflows.up = up, k\nworkflows.down = down, j\nworkflows.open = enter\n"
    "workflows.page-up = pgup\nworkflows.page-down = pgdn\n"
    "plan.proposal = P\nplan.validate = V\nplan.return = F\nplan.execute = E\nplan.land = L\nplan.review = r\n"
    "plan.status = s\n"
    "run.approve = Y\nrun.reject = N\nrun.resume = R\nrun.cancel = X\n"
    "head.remove = x\nhead.mark = space\nhead.mark-all = A\nhead.group = G\ntask.new = n\nheads.search = /\n"
    "heads.location = L\nheads.retry = r\nhead.diff = d\nhead.technical = i\n"
    "workspace.pane-next = tab\nworkspace.pane-previous = shift+tab\nwork.page-previous = [\nwork.page-next = ]\n"
    "workspace.zoom-pane = z\nworkspace.two-agents = S\n"
    "views.left = left\nviews.right = right\n"
    "view.1 = 1\nview.2 = 2\nview.3 = 3\nview.4 = 4\n"
    "app.theme = t\napp.actions = :\napp.refresh = ctrl+r\n"
    "app.back = esc\napp.help = ?\napp.exit = q\n";

/* The keys of the Epic page and of Settings, the diff page and the Onboarding
 * page, apart so that each text stays within the length C99 compilers must
 * accept. */
static const char epic_keys[] =
    "view.settings = 5\nsettings.up = up, k\nsettings.down = down, j\nsettings.page-up = pgup\nsettings.page-down = pgdn, space\n"
    "settings.change = enter\n"
    "epic.up = up, k\nepic.down = down, j\nepic.open = enter\nepic.approve = E\nepic.read = v\nepic.land = L\n"
    "epic.retry = T\nepic.pause = c\n";

static const char diff_keys[] =
    "diff.up = up, k\ndiff.down = down, j\ndiff.page-up = pgup\ndiff.page-down = pgdn\n"
    "diff.change-next = n\ndiff.change-previous = p\ndiff.file-next = tab, ]\ndiff.file-previous = shift+tab, [\n"
    "diff.note = c, enter\ndiff.note-remove = x\ndiff.send = S\ndiff.seen = space\ndiff.land = L\ndiff.talk = a\n"
    "diff.note-keep = enter\ndiff.note-line = ctrl+j\ndiff.note-cancel = esc\n";
static const char onboarding_keys[] =
    "onboarding.up = up, k\nonboarding.down = down, j\nonboarding.page-up = pgup\nonboarding.page-down = pgdn\n"
    "onboarding.open = enter\nonboarding.find = f\nonboarding.qualify = Q\nonboarding.review = r\nonboarding.intent = i\n"
    "onboarding.changes = c\nonboarding.state = s\nonboarding.source = S\nonboarding.platform = P\nonboarding.label = l\n"
    "onboarding.search = /\nonboarding.clear = x\nonboarding.export = o\nonboarding.reload = R\n"
    "onboarding.page-previous = [\nonboarding.page-next = ]\n"
    "onboarding.scroll-up = up, k\nonboarding.scroll-down = down, j\nonboarding.scroll-page-up = pgup\n"
    "onboarding.scroll-page-down = pgdn\nonboarding.continue = enter\nonboarding.apply = a\nonboarding.status = s\n"
    "onboarding.cancel = c\nonboarding.background = b\nonboarding.field-next = tab, down\n"
    "onboarding.field-previous = shift+tab, up\nonboarding.submit = enter\nonboarding.form-back = esc\n";

/* Fills rows with every action and its default chords. */
static void default_bindings(struct kt_binding rows[KEY_ACTIONS]) {
    struct kt_keymap map = {rows, KEY_ACTIONS};
    char error[TEXT];
    size_t i;
    memcpy(rows, key_rows, sizeof(key_rows));
    (void)kt_keymap_configure(&map, default_keys, sizeof(default_keys) - 1U, error, sizeof(error));
    (void)kt_keymap_configure(&map, epic_keys, sizeof(epic_keys) - 1U, error, sizeof(error));
    (void)kt_keymap_configure(&map, diff_keys, sizeof(diff_keys) - 1U, error, sizeof(error));
    (void)kt_keymap_configure(&map, onboarding_keys, sizeof(onboarding_keys) - 1U, error, sizeof(error));
    for (i = 0; i < KEY_ACTIONS; i++) rows[i].line = 0;
}

/* Rows of the other mode keep their names and chords but are live nowhere. */
static void keys_mode(struct native_keys *k) {
    size_t i;
    for (i = 0; i < KEY_ACTIONS; i++)
        if (key_modes[i] == MODE_LOCAL && k->fleet) k->bindings[i].scope = 0;
        else k->bindings[i].scope = key_rows[i].scope;
}

/* What --print-keys says about a row that is not live in this mode. */
static const char *mode_note(const struct native_keys *k, size_t row) {
    return !k->bindings[row].scope && k->fleet ? " (local only)" : "";
}

static void keys_defaults(struct native_keys *k) {
    default_bindings(k->bindings);
    k->map.bindings = k->bindings; k->map.count = KEY_ACTIONS;
    keys_mode(k);
}

/* Without a chord for terminal.leave nothing typed would ever return input to
 * Hydra, so a keys file cannot unbind it: false after restoring its default. */
static bool keep_leave(struct native_keys *k) {
    struct kt_binding rows[KEY_ACTIONS];
    if (k->bindings[KEY_TERMINAL_LEAVE].chord_count) return true;
    default_bindings(rows);
    k->bindings[KEY_TERMINAL_LEAVE] = rows[KEY_TERMINAL_LEAVE];
    return false;
}

struct native_keys *native_keys(struct app *app) {
    struct native_keys *k = &app->keys;
    if (!k->ready || k->fleet != app->fleet) {
        memset(k, 0, sizeof(*k));
        k->fleet = app->fleet;
        keys_defaults(k);
        k->ready = true;
    }
    k->map.bindings = k->bindings;
    return k;
}

/* HYDRA_TUI_KEYS names the file outright; otherwise it lives in Hydra's home. */
static bool keys_path(char *out, size_t size, bool *named) {
    const char *file = getenv("HYDRA_TUI_KEYS"), *home = getenv("HYDRA_HOME"), *user = getenv("HOME");
    int n;
    *named = file && file[0];
    out[0] = '\0';
    if (*named) n = snprintf(out, size, "%s", file);
    else if (home && home[0]) n = snprintf(out, size, "%s/tui/keys.conf", home);
    else if (user && user[0]) n = snprintf(out, size, "%s/.hydra/tui/keys.conf", user);
    else return false;
    if (n > 0 && (size_t)n < size) return true;
    out[0] = '\0';
    return false;
}

/* Records why the keys file was not applied as written, naming it. The file
 * name and reason come first so a narrow status line still shows them. */
static void keys_problem(struct native_keys *k, const char *reason, const char *outcome) {
    const char *name = strrchr(k->path, '/');
    name = name ? name + 1 : k->path;
    if (snprintf(k->problem, sizeof(k->problem), "%s %s; %s (%s)", name, reason, outcome, k->path) >= (int)sizeof(k->problem))
        (void)snprintf(k->problem, sizeof(k->problem), "%.40s %.170s; %.30s", name, reason, outcome);
}

/* Reads the whole file; NULL with a reason, or with none when it is absent. */
static char *keys_read(const char *path, size_t *length, char *reason, size_t size) {
    FILE *in = fopen(path, "rb");
    char *text;
    reason[0] = '\0';
    if (!in) {
        if (errno != ENOENT) snprintf(reason, size, "cannot be read: %s", strerror(errno));
        return NULL;
    }
    text = malloc(KEYS_FILE_LIMIT + 1U);
    *length = text ? fread(text, 1, KEYS_FILE_LIMIT + 1U, in) : 0;
    if (!text || ferror(in)) snprintf(reason, size, "cannot be read");
    else if (*length > KEYS_FILE_LIMIT) snprintf(reason, size, "is larger than 64 KiB");
    (void)fclose(in);
    if (!reason[0]) return text;
    free(text);
    return NULL;
}

/* The retired action a line of a keys file names, or NULL. */
static const char *retired_now(const char *line, size_t length, const char **name) {
    size_t i, n;
    while (length && (*line == ' ' || *line == '\t')) { line++; length--; }
    for (i = 0; i < sizeof(retired_keys) / sizeof(retired_keys[0]); i++) {
        n = strlen(retired_keys[i].name);
        if (length <= n || memcmp(line, retired_keys[i].name, n) || (line[n] != ' ' && line[n] != '\t' && line[n] != '=')) continue;
        *name = retired_keys[i].name;
        return retired_keys[i].now ? retired_keys[i].now : "";
    }
    return NULL;
}

/* Says in reason which line was the first retired action and what does its
 * job now, and how many more there were. */
static void retired_reason(char *reason, size_t size, unsigned count, unsigned line, const char *name, const char *now) {
    if (now[0]) snprintf(reason, size, "line %u: %s was removed; use %s", line, name, now);
    else snprintf(reason, size, "line %u: %s was removed and nothing replaces it", line, name);
    if (count > 1U) text_append(reason, size, " (and %u more removed actions; --print-keys lists the current ones)", count - 1U);
}

/* Takes the lines that name a retired action out of the text (blanked, so
 * that line numbers stay) and says in reason, for the first of them, which
 * line it is and what does its job now. Returns how many there were. */
static unsigned retired_lines(char *text, size_t length, char *reason, size_t size) {
    unsigned count = 0, line = 0, first_line = 0;
    const char *first = NULL, *first_now = NULL;
    size_t at = 0;
    while (at < length) {
        size_t n = 0;
        const char *name = NULL, *now;
        while (at + n < length && text[at + n] != '\n') n++;
        line++;
        now = retired_now(text + at, n, &name);
        if (now) {
            if (!count++) { first = name; first_now = now; first_line = line; }
            memset(text + at, ' ', n);
        }
        at += n + 1U;
    }
    if (count) retired_reason(reason, size, count, first_line, first, first_now);
    return count;
}

void native_keys_load(struct app *app, bool default_file) {
    struct native_keys *k = native_keys(app);
    char reason[TEXT], retired[TEXT], conflict[TEXT + 32], *text;
    size_t length = 0;
    bool named;
    k->problem[0] = '\0';
    if (!keys_path(k->path, sizeof(k->path), &named) || (!named && !default_file)) return;
    text = keys_read(k->path, &length, reason, sizeof(reason));
    if (!text) {
        if (reason[0]) keys_problem(k, reason, "using the default keys");
        else if (named) keys_problem(k, "does not exist", "using the default keys");
        return;
    }
    if (retired_lines(text, length, retired, sizeof(retired))) keys_problem(k, retired, "other lines applied");
    if (!kt_keymap_configure(&k->map, text, length, reason, sizeof(reason)))
        keys_problem(k, reason, "other lines applied");
    free(text);
    if (!keep_leave(k) && !k->problem[0]) keys_problem(k, "leaves terminal.leave unbound", "its default is kept");
    keys_mode(k);
    if (key_chain_check(k->bindings, KEY_ACTIONS, reason, sizeof(reason))) return;
    keys_defaults(k);
    snprintf(conflict, sizeof(conflict), "has conflicting keys: %s", reason);
    keys_problem(k, conflict, "using the default keys");
}

void native_keys_print(struct app *app, FILE *out) {
    struct native_keys *k = native_keys(app);
    size_t i;
    const char *group = NULL;
    fputs("# Hydra TUI keys: every key of the control centre, by action. The first group\n"
          "# works while you type to an attached agent; the others are the keys of a view.\n"
          "# One \"action = chord[, chord]\" per line; \"none\" unbinds; \"#\" starts a comment.\n"
          "# A chord is one to four keys pressed in order, such as ctrl+] or ctrl+\\ x.\n"
          "# Save as $HYDRA_HOME/tui/keys.conf (default ~/.hydra) or name a file in HYDRA_TUI_KEYS.\n", out);
    for (i = 0; i < KEY_ACTIONS; i++) {
        char line[256];
        if (!group || strcmp(group, key_rows[i].group)) { group = key_rows[i].group; fprintf(out, "# %s\n", group); }
        (void)kt_binding_config(&k->bindings[i], line, sizeof(line));
        fprintf(out, "%-46s # %s%s\n", line, k->bindings[i].label, mode_note(k, i));
    }
}

bool key_text(struct app *app, enum key_action action, char *out, size_t size) {
    const struct kt_binding *b = &native_keys(app)->bindings[action];
    if (size) out[0] = '\0';
    if (!b->chord_count) return false;
    (void)kt_chord_format(&b->chords[0], out, size);
    return true;
}

/* Appends the first chord of the action named in braces at text; false when
 * the name is unknown or the action is unbound. Returns the reference's end. */
static bool hint_reference(struct app *app, const char *text, const char *end, const char **next, char *out, size_t size) {
    const char *close = memchr(text, '}', (size_t)(end - text));
    const struct kt_binding *b;
    char name[64], chord[96];
    if (!close || (size_t)(close - text) > sizeof(name)) return false;
    memcpy(name, text + 1, (size_t)(close - text) - 1U);
    name[close - text - 1] = '\0';
    b = kt_keymap_find(&native_keys(app)->map, name);
    if (!b || !b->chord_count) return false;
    (void)kt_chord_format(&b->chords[0], chord, sizeof(chord));
    text_append(out, size, "%s", chord);
    *next = close + 1;
    return true;
}

/* Expands one segment into out; false when it names an unbound action. */
static bool hint_segment(struct app *app, const char *text, const char *end, char *out, size_t size) {
    out[0] = '\0';
    while (text < end) {
        const char *brace = memchr(text, '{', (size_t)(end - text));
        text_append(out, size, "%.*s", (int)((brace ? brace : end) - text), text);
        if (!brace) break;
        if (!hint_reference(app, brace, end, &text, out, size)) return false;
    }
    return true;
}

/* One segment's text: its expansion, or the alternative after '~' when it
 * names an unbound action. False when the segment is left out. */
static bool hint_text(struct app *app, const char *segment, const char *end, char *out, size_t size) {
    const char *alternative = memchr(segment, '~', (size_t)(end - segment));
    if (hint_segment(app, segment, alternative ? alternative : end, out, size)) return true;
    if (!alternative) return false;
    out[0] = '\0';
    text_append(out, size, "%.*s", (int)(end - alternative) - 1, alternative + 1);
    return true;
}

void key_hint(struct app *app, char *out, size_t size, const char *separator, const char *template_text) {
    const char *segment = template_text;
    if (!size) return;
    out[0] = '\0';
    while (*segment) {
        const char *end = strchr(segment, '|');
        char text[512];
        if (!end) end = segment + strlen(segment);
        if (hint_text(app, segment, end, text, sizeof(text))) {
            if (out[0]) text_append(out, size, "%s", separator);
            text_append(out, size, "%s", text);
        }
        segment = *end ? end + 1 : end;
    }
}

/* The keys of chord after its first skip, as a chord of their own. */
static void chord_rest(const struct kt_chord *chord, unsigned skip, struct kt_chord *rest) {
    unsigned i;
    memset(rest, 0, sizeof(*rest));
    for (i = skip; i < chord->count; i++) rest->keys[rest->count++] = chord->keys[i];
}

bool key_pending_text(struct app *app, char *out, size_t size) {
    struct native_keys *k = native_keys(app);
    const struct kt_chord *pending = &k->state.pending;
    char text[96];
    const char *join = " ";
    size_t i;
    unsigned c;
    if (!pending->count) return false;
    (void)kt_chord_format(pending, text, sizeof(text));
    snprintf(out, size, "%s %s ", text, app->ascii ? "..." : "\xe2\x80\xa6");
    for (i = 0; i < KEY_ACTIONS; i++) {
        const struct kt_binding *b = &k->bindings[i];
        for (c = 0; c < b->chord_count; c++) {
            struct kt_chord rest;
            if (!(b->scope & KEY_SCOPE_TERMINAL) || !kt_chord_extends(&b->chords[c], pending)) continue;
            chord_rest(&b->chords[c], pending->count, &rest);
            (void)kt_chord_format(&rest, text, sizeof(text));
            text_append(out, size, "%s%s %s", join, text, b->label);
            join = dot(app);
        }
    }
    return true;
}
