#include "internal.h"
#include "attention.h"
#include "inbox.h"
/* Answering an agent that waits, from Inbox: what it asks, read from the
 * request its hook recorded (lib/agent_reply.sh), and the dialogs that answer
 * it. Every answer goes through `hydra reply` with the ID of the wait it was
 * written for, so one that comes too late reaches no other question. */

#define REPLY_TEXT 4096
/* Questions one request may ask here, and the longest wait ID. */
#define REPLY_QUESTIONS 8
#define WAIT_ID (3 * TEXT)

bool inbox_wait_answerable(const struct head *h) { return h->waiting_reply[0] != '\0'; }

/* A file of the wait's request; empty when its path does not fit. */
static void request_path(const struct head *h, const char *file, char *out, size_t size) {
    const char *sum = strrchr(h->waiting_key, '/');
    if (!strcmp(h->waiting, "turn")) text_set(out, size, "%s/instances/%s/requests/turn/%s", h->source, h->instance, file);
    else text_set(out, size, "%s/instances/%s/requests/%s-%s/%s", h->source, h->instance, h->waiting_since,
                  sum ? sum + 1 : h->waiting_key, file);
}

void inbox_wait_text(const struct head *h, char *out, size_t size) {
    char path[SOURCE_TEXT + 2 * TEXT + 64], note[TEXT + 80];
    FILE *file;
    size_t length;
    out[0] = '\0';
    if (!inbox_wait_answerable(h)) return;
    request_path(h, "text", path, sizeof(path));
    if (!(file = fopen(path, "rb"))) return;
    length = fread(out, 1U, size - 1U, file);
    if (length == size - 1U && fgetc(file) != EOF) {
        snprintf(note, sizeof(note), "\n(cut here; hydra reply %.200s shows all of it)", h->branch);
        for (length -= strlen(note); length && ((unsigned char)out[length] & 0xC0U) == 0x80U; length--) {}
        length += (size_t)snprintf(out + length, size - length, "%s", note);
    }
    fclose(file);
    while (length && out[length - 1U] == '\n') length--;
    out[length] = '\0';
}

/* How many questions the request asks: the lines of its `questions` file. */
static size_t question_count(const struct head *h) {
    char path[SOURCE_TEXT + 2 * TEXT + 64];
    size_t count = 0;
    FILE *file;
    int c;
    request_path(h, "questions", path, sizeof(path));
    if (!(file = fopen(path, "rb"))) return 0;
    while ((c = fgetc(file)) != EOF) if (c == '\n') count++;
    fclose(file);
    return count;
}

/* ---- the text above a form ------------------------------------------------ */

/* The rows a form's text may take, so its fields stay on the screen. */
static int body_room(const struct app *app, size_t fields) {
    int rows = app->rows - 10 - 4 * (int)fields;
    return rows < 3 ? 3 : rows;
}

static int body_width(const struct app *app) { return (app->cols - 4 < 70 ? app->cols - 4 : 70) - 6; }

/* Leaves the first rows of a text that fit, or for a finished turn the last
 * ones, where the agent says what it wants; a cut says how to read the rest. */
static void excerpt(const struct app *app, char *text, size_t size, int room, bool tail) {
    static const char more[] = "(enter in Inbox shows all of it)";
    char *line;
    if (kt_paragraph_height(text, body_width(app)) <= room) return;
    room--;
    if (tail) {
        while ((line = strchr(text, '\n')) != NULL && kt_paragraph_height(text, body_width(app)) > room)
            memmove(text, line + 1, strlen(line + 1) + 1U);
    } else while ((line = strrchr(text, '\n')) != NULL && kt_paragraph_height(text, body_width(app)) > room) *line = '\0';
    /* One long line is left: its start says the most. */
    while (kt_paragraph_height(text, body_width(app)) > room) {
        size_t length = strlen(text) * 3U / 4U;
        while (length && ((unsigned char)text[length] & 0xC0U) == 0x80U) length--;
        text[length] = '\0';
    }
    if (tail) {
        memmove(text + sizeof(more), text, strlen(text) + 1U < size - sizeof(more) ? strlen(text) + 1U : size - sizeof(more));
        memcpy(text, more, sizeof(more) - 1U);
        text[sizeof(more) - 1U] = '\n';
        text[size - 1U] = '\0';
    } else text_append(text, size, "\n%s", more);
}

static bool answer_given(void *context, const char *text, char *error, size_t capacity) {
    (void)context;
    if (text[strspn(text, " ")]) return true;
    copy_text(error, capacity, "Write an answer, or press esc");
    return false;
}

/* ---- sending ---------------------------------------------------------------- */

/* What an answer is for, copied before its dialog opens: the list may be read
 * again while the user writes. */
struct waited { char branch[TEXT], id[WAIT_ID]; };

static struct waited waited_of(const struct head *h) {
    struct waited w;
    copy_text(w.branch, sizeof(w.branch), h->branch);
    snprintf(w.id, sizeof(w.id), "%s:%s:%s", h->instance, h->waiting_since, h->waiting_key);
    return w;
}

/* Runs hydra reply with the answer's arguments. What the user wrote is kept
 * with a failure, to be copied from there. */
static void send_answer(struct app *app, struct waited *w, char *const answer[], const char *done, const char *wrote) {
    char *argv[6 + 2 * REPLY_QUESTIONS + 1] = {(char *)app->hydra, (char *)"reply", w->branch, (char *)"--wait", w->id};
    char output[8192], text[TEXT + 64];
    size_t count = 5, i;
    for (i = 0; answer[i] && count + 1U < sizeof(argv) / sizeof(argv[0]); i++) argv[count++] = answer[i];
    notice_set(app, "Sending to the agent of %.200s...", w->branch);
    if (run_captured(app, argv, output, sizeof(output), 30000L) == 0) {
        snprintf(text, sizeof(text), "%s: %.200s", done, w->branch);
        toast(app, KT_TOAST_SUCCESS, text);
        native_observations_tick(app, true);
        return;
    }
    if (!output[0]) copy_text(output, sizeof(output), "The command produced no output.");
    if (wrote[0]) text_append(output, sizeof(output), "\n\nYou wrote:\n%s", wrote);
    snprintf(text, sizeof(text), "The agent of %.200s did not get your reply", w->branch);
    copy_text(app->notice, sizeof(app->notice), text);
    action_failed(app, text, output);
    show_result(app, text, output);
    native_observations_tick(app, true);
}

static void nothing_sent(struct app *app) {
    copy_text(app->notice, sizeof(app->notice), "Nothing was sent; the agent still waits.");
}

/* ---- the dialogs -------------------------------------------------------------- */

/* Y: allows exactly the request that is shown, whole; the dialog scrolls. */
static void allow(struct app *app, const struct head *h) {
    struct waited w = waited_of(h);
    char request[INBOX_REQUEST_TEXT], body[INBOX_REQUEST_TEXT + 2 * TEXT];
    char *answer[] = {(char *)"--allow", NULL};
    inbox_wait_text(h, request, sizeof(request));
    text_set(body, sizeof(body), "The agent of %s asks for permission: %s\n\n%s", h->branch, h->waiting_detail, request);
    if (!dialog_confirm(app, "Allow this once", body, "Allow", false)) { nothing_sent(app); return; }
    send_answer(app, &w, answer, "Allowed", "");
}

/* N: refuses it. With a reason the agent goes on and is told why. */
static void refuse(struct app *app, const struct head *h) {
    struct waited w = waited_of(h);
    char body[TEXT * 3], why[REPLY_TEXT] = "";
    char *with[] = {(char *)"--deny", (char *)"--", why, NULL}, *without[] = {(char *)"--deny", NULL};
    struct kt_textinput input;
    struct kt_field field = {0};
    kt_textinput_init(&input, why, sizeof(why));
    field.kind = KT_FIELD_TEXT; field.input = &input;
    field.label = "What to do instead (optional)";
    field.hint = "With a reason the agent goes on; without one it stops";
    snprintf(body, sizeof(body), "The agent of %.200s asks for permission: %s", h->branch, h->waiting_detail);
    if (dialog_form_body(app, "Refuse", body, &field, 1) != 0) { nothing_sent(app); return; }
    send_answer(app, &w, why[strspn(why, " ")] ? with : without, "Refused", why);
}

/* a on a question: one field for each that the agent asks. */
static void answer_questions(struct app *app, const struct head *h) {
    static char replies[REPLY_QUESTIONS][REPLY_TEXT];
    static const char hint[] = "A number (1,3 if you may choose any), or your own words";
    struct waited w = waited_of(h);
    struct kt_textinput inputs[REPLY_QUESTIONS];
    struct kt_field fields[REPLY_QUESTIONS];
    char body[INBOX_REQUEST_TEXT], labels[REPLY_QUESTIONS][32], wrote[REPLY_TEXT] = "";
    char *answer[2 * REPLY_QUESTIONS + 1] = {NULL};
    size_t count = question_count(h), i;
    if (!count || count > REPLY_QUESTIONS) {
        toast(app, KT_TOAST_ERROR, "These questions can only be answered in the agent's terminal; o opens it");
        return;
    }
    memset(fields, 0, sizeof(fields));
    for (i = 0; i < count; i++) {
        replies[i][0] = '\0';
        kt_textinput_init(&inputs[i], replies[i], sizeof(replies[i]));
        inputs[i].validate = answer_given;
        snprintf(labels[i], sizeof(labels[i]), count > 1U ? "Answer %zu" : "Answer", i + 1U);
        fields[i].kind = KT_FIELD_TEXT; fields[i].input = &inputs[i]; fields[i].label = labels[i];
        answer[2U * i] = (char *)"--answer"; answer[2U * i + 1U] = replies[i];
    }
    fields[count - 1U].hint = hint;
    inbox_wait_text(h, body, sizeof(body));
    excerpt(app, body, sizeof(body), body_room(app, count), false);
    if (dialog_form_body(app, "Answer", body, fields, count) != 0) { nothing_sent(app); return; }
    for (i = 0; i < count; i++) text_append(wrote, sizeof(wrote), "%s%s", i ? "\n" : "", replies[i]);
    send_answer(app, &w, answer, "Answered", wrote);
}

/* a on a finished turn: the next message to the agent, below the end of what
 * it said last. */
static void write_back(struct app *app, const struct head *h) {
    struct waited w = waited_of(h);
    char body[INBOX_REQUEST_TEXT], text[REPLY_TEXT] = "";
    char *answer[] = {(char *)"--", text, NULL};
    struct kt_textinput input;
    struct kt_field field = {0};
    kt_textinput_init(&input, text, sizeof(text));
    input.validate = answer_given;
    field.kind = KT_FIELD_TEXT; field.input = &input; field.label = "Your message";
    inbox_wait_text(h, body, sizeof(body));
    excerpt(app, body, sizeof(body), body_room(app, 1), true);
    if (dialog_form_body(app, "Reply", body, &field, 1) != 0) { nothing_sent(app); return; }
    send_answer(app, &w, answer, "Sent", text);
}

/* ---- the keys ------------------------------------------------------------------- */

bool inbox_reply_applies(const struct head *h, enum key_action action) {
    if (action == KEY_INBOX_APPROVE || action == KEY_INBOX_REJECT) return !strcmp(h->waiting_reply, "decision");
    return action == KEY_INBOX_REPLY && (!strcmp(h->waiting_reply, "answers") || !strcmp(h->waiting_reply, "prompt"));
}

void inbox_reply_perform(struct app *app, const struct head *h, enum key_action action) {
    if (action == KEY_INBOX_APPROVE) allow(app, h);
    else if (action == KEY_INBOX_REJECT) refuse(app, h);
    else if (!strcmp(h->waiting_reply, "answers")) answer_questions(app, h);
    else write_back(app, h);
}
