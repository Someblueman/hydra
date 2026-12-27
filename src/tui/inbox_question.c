#include "internal.h"
#include "attention.h"
#include "inbox.h"
#include "../kettle/markdown.h"
/* The question in Inbox: what an agent wants, the exact command or text, and
 * the answers as a list, each with its key and a place to click. */

/* ---- the answers ------------------------------------------------------------ */

static const char *wait_words(const struct head *h, enum key_action action) {
    switch (action) {
    case KEY_INBOX_APPROVE: return "Allow it once";
    case KEY_INBOX_REJECT: return "Refuse, and say what to do instead";
    case KEY_INBOX_REPLY: return head_turn_over(h) ? "Write to the agent" : "Answer the question";
    case KEY_INBOX_GOTO: return "Open the conversation";
    case KEY_INBOX_SEEN: return head_turn_over(h) ? "Put it away until its next turn ends" : "Put it away for now";
    default: return NULL;
    }
}

/* What a key does to this kind of item, where the general words say less. */
static const char *kind_words(const struct app *app, const struct inbox_entry *e, enum key_action action) {
    if (e->kind == INBOX_WAIT) return wait_words(&app->model.heads[e->index], action);
    if (e->kind == INBOX_HEAD && action == KEY_INBOX_RESUME) return "Restart its terminal and agent";
    if (e->kind == INBOX_PLAN && action == KEY_INBOX_APPROVE) return "Approve the plan and run it";
    if (e->kind == INBOX_GATE && action == KEY_INBOX_APPROVE) return "Approve the gate";
    if (e->kind == INBOX_EPIC && action == KEY_INBOX_APPROVE) return "Approve the epic and run it";
    if (e->kind == INBOX_WAKE) return wake_words(&app->wakes->list[e->index], action);
    if (e->kind == INBOX_PULL && action == KEY_INBOX_RETURN) return "Send it to the agent";
    return NULL;
}

const char *inbox_action_title(struct app *app, enum key_action action) {
    static const struct { enum key_action action; const char *words; } general[] = {
        {KEY_INBOX_APPROVE, "Approve"}, {KEY_INBOX_REJECT, "Reject"}, {KEY_INBOX_REPLY, "Reply"},
        {KEY_INBOX_RESUME, "Resume the run"}, {KEY_INBOX_RETURN, "Request changes, with a note"},
        {KEY_INBOX_LAND, "Land it in your branch"}, {KEY_INBOX_REVIEW, "Review the evidence"},
        {KEY_INBOX_CHECK, "Run its check"}, {KEY_INBOX_REMOVE, "Remove what is left"}, {KEY_INBOX_GOTO, "Open it in Work"},
        {KEY_INBOX_SEEN, "Mark it seen, without deciding"}};
    const struct inbox_entry *e = inbox_selected(app);
    const char *words = e ? kind_words(app, e, action) : NULL;
    size_t i;
    for (i = 0; !words && i < sizeof(general) / sizeof(general[0]); i++) if (general[i].action == action) words = general[i].words;
    return words;
}

static const enum key_action choices[] = {
    KEY_INBOX_APPROVE, KEY_INBOX_REJECT, KEY_INBOX_REPLY, KEY_INBOX_RESUME, KEY_INBOX_RETURN, KEY_INBOX_LAND,
    KEY_INBOX_REVIEW, KEY_INBOX_CHECK, KEY_INBOX_REMOVE, KEY_INBOX_GOTO, KEY_INBOX_SEEN};
#define CHOICES (sizeof(choices) / sizeof(choices[0]))

static size_t choice_count(const struct app *app) {
    size_t i, count = 0;
    for (i = 0; i < CHOICES; i++) count += inbox_applies(app, choices[i]);
    return count;
}

void inbox_choices(struct app *app) {
    size_t i;
    if (app->line + 1 < app->limit) app->line++;
    for (i = 0; i < CHOICES && app->line < app->limit; i++) if (inbox_applies(app, choices[i])) choice_row(app, choices[i], inbox_action_title(app, choices[i]), 1);
}

/* ---- what the agent wants ----------------------------------------------------- */

/* The tool's name: waiting_detail is "Bash: make install". */
static size_t tool_length(const struct head *h) { return strcspn(h->waiting_detail, ":"); }

static bool tool_is(const struct head *h, const char *name) {
    return strlen(name) == tool_length(h) && !strncmp(h->waiting_detail, name, strlen(name));
}

static void wants(const struct head *h, char *out, size_t size) {
    static const struct { const char *tool, *text; } known[] = {
        {"Bash", "wants to run a command"}, {"Edit", "wants to change a file"}, {"MultiEdit", "wants to change a file"},
        {"Write", "wants to write a file"}, {"NotebookEdit", "wants to change a notebook"}, {"Read", "wants to read a file"},
        {"WebFetch", "wants to read a web page"}, {"WebSearch", "wants to search the web"}, {"ExitPlanMode", "has a plan for you"}};
    const char *agent = h->profile[0] && strcmp(h->profile, "-") ? h->profile : "The agent";
    size_t i;
    if (head_turn_over(h)) { text_set(out, size, "%s finished its turn", agent); return; }
    if (!strcmp(h->waiting, "question")) { text_set(out, size, "%s has a question for you", agent); return; }
    for (i = 0; i < sizeof(known) / sizeof(known[0]); i++)
        if (tool_is(h, known[i].tool)) { text_set(out, size, "%s %s", agent, known[i].text); return; }
    if (!h->waiting_detail[0]) text_set(out, size, "%s needs your permission", agent);
    else text_set(out, size, "%s wants to use %.*s", agent, (int)tool_length(h), h->waiting_detail);
}

/* What stands in the box: the request as its hook recorded it; without one,
 * the line that came with the wait. A command starts with its prompt sign. */
static void request_text(const struct head *h, char *out, size_t size) {
    static const char command[] = "command: ";
    const char *rest = h->waiting_detail + tool_length(h);
    inbox_wait_text(h, out, size);
    if (!out[0] && strcmp(h->waiting, "question") && *rest == ':') {
        text_set(out, size, tool_is(h, "Bash") ? "$%s" : "%s", rest + (tool_is(h, "Bash") ? 1 : 2));
        return;
    }
    if (!out[0]) copy_text(out, size, h->waiting_detail);
    else if (tool_is(h, "Bash") && !strncmp(out, command, sizeof(command) - 1U)) {
        memmove(out + 2, out + sizeof(command) - 1U, strlen(out + sizeof(command) - 1U) + 1U);
        memcpy(out, "$ ", 2U);
    }
}

/* The rows of one line of the request, wrapped. */
static int line_rows(const char *line, size_t length, int width) {
    int columns = 0;
    size_t at = 0;
    while (at < length) {
        uint32_t cp;
        size_t used = kt_utf8_decode(line + at, length - at, &cp);
        if (!used) break;
        at += used;
        columns += cp == '\t' ? 4 - columns % 4 : kt_codepoint_width(cp) > 0 ? kt_codepoint_width(cp) : 0;
    }
    return columns <= width ? 1 : (columns + width - 1) / width;
}

static void draw_source(struct app *app, struct kt_rect r, const char *line, size_t length, const char *language) {
    int row;
    for (row = 0; row < r.height; row++) {
        struct kt_canvas view;
        if (!kt_canvas_view(&view, &app->frame, (struct kt_rect){r.x, r.y + row, r.width, 1})) return;
        kt_code_line(&view, (struct kt_rect){-row * r.width, 0, (row + 1) * r.width, 1}, line, length, language);
    }
}

/* The rows of the box that text needs, at most `room`; *whole is false when
 * some of it does not fit. A cut comes between lines where there are several. */
static int box_rows(const char *text, int width, int room, bool *whole) {
    const char *line, *end;
    int rows = 0;
    *whole = true;
    for (line = text; line; line = *end ? end + 1 : NULL) {
        int height;
        end = line + strcspn(line, "\n");
        height = line_rows(line, (size_t)(end - line), width);
        if (rows + height > room) { *whole = false; return rows ? rows : room; }
        rows += height;
    }
    return rows;
}

/* The request in a sunken box of at most `room` rows; false when some of it
 * did not fit. */
static bool draw_box(struct app *app, const char *text, int room, const char *language) {
    struct kt_rect box = {app->content_x, app->line, app->content_width, 2}, in;
    const char *line, *end;
    int rows, width = box.width - 4;
    bool whole;
    if (width < 8 || room < 3) return false;
    rows = box_rows(text, width, room - 2, &whole);
    box.height += rows;
    kt_fill(&app->frame, box, KT_STYLE(KT_COLOR_TEXT, KT_COLOR_SUNKEN, 0));
    if (!app->rich) kt_box(&app->frame, box, &kt_border_rounded, KT_FAINT);
    in = (struct kt_rect){box.x + 2, box.y + 1, width, 0};
    for (line = text; line && rows > 0; line = *end ? end + 1 : NULL) {
        end = line + strcspn(line, "\n");
        in.height = line_rows(line, (size_t)(end - line), width);
        if (in.height > rows) in.height = rows;
        draw_source(app, in, line, (size_t)(end - line), language);
        in.y += in.height; rows -= in.height;
    }
    app->line += box.height;
    return whole;
}

/* What an agent said at the end of its turn is Markdown. Of a long text the
 * end shows, where the agent says what it wants. */
static bool draw_said(struct app *app, const char *text, int room) {
    int rows = kt_markdown(NULL, (struct kt_rect){0, 0, app->content_width, 1}, text, 0), shown = rows < room ? rows : room;
    if (shown < 1) return false;
    (void)kt_markdown(&app->frame, (struct kt_rect){app->content_x, app->line, app->content_width, shown}, text, rows - shown);
    app->line += shown;
    return rows <= room;
}

/* One sentence about the answers that the list of them cannot say. */
static const char *remark(const struct head *h) {
    if (!strcmp(h->waiting_reply, "decision")) return "A tool that you allow may still be running when this leaves the list.";
    if (!strcmp(h->waiting_reply, "answers")) return "If you answer in its terminal first, that answer stands.";
    if (!strcmp(h->waiting_reply, "prompt")) return "It has not said whether the task is done.";
    if (head_turn_over(h)) return "It has not said whether the task is done. You write to it in its conversation.";
    return "Answer this in its terminal. A tool you approved there stays listed until it finishes.";
}

void inbox_question_page(struct app *app, const struct head *h) {
    char text[INBOX_REQUEST_TEXT], line[TEXT + 96], age[48];
    int room;
    bool whole;
    wants(h, line, sizeof(line));
    paragraph(app, line, KT_STRONG);
    epoch_age_text(h->waiting_since, age, sizeof(age));
    text_set(line, sizeof(line), "%s%s%s", h->branch, dot(app), age);
    paragraph(app, line, KT_MUTED);
    if (app->line < app->limit) app->line++;
    /* The answers and the remark keep their rows. */
    room = app->limit - app->line - (int)choice_count(app) - 5;
    request_text(h, text, sizeof(text));
    if (!text[0]) whole = true;
    else if (head_turn_over(h)) whole = draw_said(app, text, room);
    else whole = draw_box(app, text, room, tool_is(h, "Bash") ? "sh" : NULL);
    if (head_remote(h) && inbox_wait_answerable(h)) paragraph(app, "enter reads all of it from the host", KT_MUTED);
    else if (!whole) paragraph(app, "enter shows all of it", KT_MUTED);
    inbox_choices(app);
    if (app->line + 1 < app->limit) app->line++;
    paragraph(app, remark(h), KT_MUTED);
}
