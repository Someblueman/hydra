#include "internal.h"
#include "actions.h"
#include "observations.h"
#include "remote_view.h"
#include "attention.h"
#include "inbox.h"
#include "setup_json.h"
#include <stdlib.h>
/* Answering an agent that waits, from Inbox: what it asks, read from the
 * request its hook recorded (src/fleet/waiting), and the dialogs that answer
 * it. Every answer goes through `hydra reply` with the ID of the wait it was
 * written for, so one that comes too late reaches no other question. For a
 * head on another host both go through `hydra fleet reply`. */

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

/* Ends a text that fills out with how to read the rest. */
static size_t cut_note(char *out, size_t length, size_t size, const char *command, const char *branch) {
    char note[TEXT + 80];
    snprintf(note, sizeof(note), "\n(cut here; hydra %s %.200s shows all of it)", command, branch);
    for (length -= strlen(note); length && ((unsigned char)out[length] & 0xC0U) == 0x80U; length--) {}
    return length + (size_t)snprintf(out + length, size - length, "%s", note);
}

void inbox_wait_text(const struct head *h, char *out, size_t size) {
    char path[SOURCE_TEXT + 2 * TEXT + 64];
    FILE *file;
    size_t length;
    out[0] = '\0';
    if (!inbox_wait_answerable(h) || head_remote(h)) return;
    request_path(h, "text", path, sizeof(path));
    if (!(file = fopen(path, "rb"))) return;
    length = fread(out, 1U, size - 1U, file);
    if (length == size - 1U && fgetc(file) != EOF) length = cut_note(out, length, size, "reply", h->branch);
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

/* ---- the command ---------------------------------------------------------- */

/* What an answer is for, copied before its dialog opens: the list may be read
 * again while the user writes. host is empty for a local head. */
struct waited { char name[TEXT], branch[TEXT], id[WAIT_ID], host[128], project[SOURCE_TEXT]; };
#define REPLY_ARGS 12

static struct waited waited_of(const struct head *h) {
    struct waited w;
    copy_text(w.name, sizeof(w.name), h->branch);
    copy_text(w.branch, sizeof(w.branch), head_remote(h) ? h->remote_branch : h->branch);
    copy_text(w.host, sizeof(w.host), h->remote_host);
    copy_text(w.project, sizeof(w.project), h->remote_project);
    snprintf(w.id, sizeof(w.id), "%s:%s:%s", h->instance, h->waiting_since, h->waiting_key);
    return w;
}

/* The command up to the answer; how many of the REPLY_ARGS words it takes. */
static size_t reply_command(const struct app *app, struct waited *w, char **argv) {
    char *remote[] = {(char *)"fleet", (char *)"reply", w->host, (char *)"--project", w->project, (char *)"--timeout", (char *)"20", (char *)"--"};
    size_t count = 0, i;
    argv[count++] = (char *)app->hydra;
    if (w->host[0]) for (i = 0; i < sizeof(remote) / sizeof(remote[0]); i++) argv[count++] = remote[i];
    else argv[count++] = (char *)"reply";
    argv[count++] = w->branch; argv[count++] = (char *)"--wait"; argv[count++] = w->id;
    return count;
}

/* The next look at the head shows what became of the wait. */
static void observe_again(struct app *app, const struct waited *w) {
    if (w->host[0]) { native_observations_cancel(app, 5); app->remote_next = 0; }
    native_observations_tick(app, true);
}

/* Replaces a fleet answer by its message. False when it leaves open whether
 * the agent got the reply. */
static bool remote_failure(char *output, size_t size) {
    struct sj_token tokens[64];
    struct sj_doc doc;
    char code[64] = "", message[2 * TEXT] = "";
    if (sj_parse(&doc, output, strlen(output), tokens, 64)) return false;
    (void)sj_path_text(&doc, 0, "error.code", code, sizeof(code));
    (void)sj_path_text(&doc, 0, "error.message", message, sizeof(message));
    text_set(output, size, "%s (%s)", message[0] ? message : "The host gave no reason", code[0] ? code : "unknown");
    return code[0] && strcmp(code, "outcome_unknown") && strcmp(code, "unconfirmed");
}

/* ---- the request of a remote head ------------------------------------------- */

/* A request is at most 128 KiB, and JSON may escape it. */
#define REMOTE_ANSWER (512U * 1024U)
#define REMOTE_TOKENS 512

static bool parse_request(const char *answer, const struct waited *w, char *out, size_t size, size_t *questions) {
    struct sj_token tokens[REMOTE_TOKENS];
    struct sj_doc doc;
    char id[WAIT_ID];
    int list;
    if (sj_parse(&doc, answer, strlen(answer), tokens, REMOTE_TOKENS) || !sj_path_text(&doc, 0, "data.id", id, sizeof(id)) || strcmp(id, w->id)) return false;
    list = sj_path(&doc, 0, "data.questions");
    if (questions) *questions = sj_type_of(&doc, list) == SJ_ARRAY ? (size_t)tokens[list].size : 0U;
    if (!sj_lines(&doc, sj_path(&doc, 0, "data.text"), out, size) && out[0]) (void)cut_note(out, strlen(out), size, "fleet reply", w->host);
    return true;
}

static bool remote_request(struct app *app, struct waited *w, char *out, size_t size, size_t *questions) {
    char *argv[REPLY_ARGS + 1] = {NULL}, *answer = malloc(REMOTE_ANSWER), title[TEXT + 64];
    bool read = false;
    (void)reply_command(app, w, argv);
    if (!answer) { toast(app, KT_TOAST_ERROR, "Not enough memory to read the request"); return false; }
    notice_set(app, "Reading what the agent of %.200s asks...", w->name);
    if (run_captured(app, argv, answer, REMOTE_ANSWER, 30000L) == 0) read = parse_request(answer, w, out, size, questions);
    app->notice[0] = '\0';
    if (!read) {
        snprintf(title, sizeof(title), "Could not read what the agent of %.200s asks", w->name);
        (void)remote_failure(answer, REMOTE_ANSWER);
        show_result(app, title, answer);
        observe_again(app, w);
    }
    free(answer);
    return read;
}

bool inbox_read_request(struct app *app, const struct head *h, char *out, size_t size, size_t *questions) {
    struct waited w = waited_of(h);
    out[0] = '\0';
    if (questions) *questions = 0;
    if (!inbox_wait_answerable(h)) return true;
    if (head_remote(h)) return remote_request(app, &w, out, size, questions);
    inbox_wait_text(h, out, size);
    if (questions) *questions = question_count(h);
    return true;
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

/* Runs hydra reply with the answer's arguments, on the head's host when it has
 * one. What the user wrote is kept with a failure, to be copied from there. */
static bool send_answer(struct app *app, struct waited *w, char *const answer[], const char *done, const char *wrote) {
    char *argv[REPLY_ARGS + 2 * REPLY_QUESTIONS + 1] = {NULL};
    char output[8192], text[TEXT + 64];
    bool unsent = true;
    size_t count = reply_command(app, w, argv), i;
    for (i = 0; answer[i] && count + 1U < sizeof(argv) / sizeof(argv[0]); i++) argv[count++] = answer[i];
    notice_set(app, "Sending to the agent of %.200s...", w->name);
    if (run_captured(app, argv, output, sizeof(output), 30000L) == 0) {
        snprintf(text, sizeof(text), "%s: %.200s", done, w->name);
        toast(app, KT_TOAST_SUCCESS, text);
        observe_again(app, w);
        return true;
    }
    if (w->host[0]) unsent = remote_failure(output, sizeof(output));
    if (!output[0]) copy_text(output, sizeof(output), "The command produced no output.");
    if (wrote[0]) text_append(output, sizeof(output), "\n\nYou wrote:\n%s", wrote);
    snprintf(text, sizeof(text), unsent ? "The agent of %.200s did not get your reply" : "It is not known whether the agent of %.200s got your reply", w->name);
    copy_text(app->notice, sizeof(app->notice), text);
    action_failed(app, text, output);
    show_result(app, text, output);
    observe_again(app, w);
    return false;
}

bool inbox_reply_send(struct app *app, const struct head *h, char *text) {
    struct waited w = waited_of(h);
    char *answer[] = {(char *)"--", text, NULL};
    return send_answer(app, &w, answer, "Sent", "");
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
    if (!inbox_read_request(app, h, request, sizeof(request), NULL)) return;
    text_set(body, sizeof(body), "The agent of %s asks for permission: %s\n\n%s", h->branch, h->waiting_detail, request);
    if (!dialog_confirm(app, "Allow this once", body, "Allow", false)) { nothing_sent(app); return; }
    (void)send_answer(app, &w, answer, "Allow sent", "");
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
    (void)send_answer(app, &w, why[strspn(why, " ")] ? with : without, "Refusal sent", why);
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
    size_t count, i;
    if (!inbox_read_request(app, h, body, sizeof(body), &count)) return;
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
    excerpt(app, body, sizeof(body), body_room(app, count), false);
    if (dialog_form_body(app, "Answer", body, fields, count) != 0) { nothing_sent(app); return; }
    for (i = 0; i < count; i++) text_append(wrote, sizeof(wrote), "%s%s", i ? "\n" : "", replies[i]);
    (void)send_answer(app, &w, answer, "Answered", wrote);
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
    if (!inbox_read_request(app, h, body, sizeof(body), NULL)) return;
    excerpt(app, body, sizeof(body), body_room(app, 1), true);
    if (dialog_form_body(app, "Reply", body, &field, 1) != 0) { nothing_sent(app); return; }
    (void)send_answer(app, &w, answer, "Sent", text);
}

/* ---- the keys ------------------------------------------------------------------- */

bool inbox_reply_applies(const struct head *h, enum key_action action) {
    if (action == KEY_INBOX_APPROVE || action == KEY_INBOX_REJECT) return !strcmp(h->waiting_reply, "decision");
    return action == KEY_INBOX_REPLY && (!strcmp(h->waiting_reply, "answers") || !strcmp(h->waiting_reply, "prompt"));
}

void inbox_reply_perform(struct app *app, const struct head *row, enum key_action action) {
    /* The model may be replaced while a dialog is open or a host answers. */
    const struct head copy = *row, *h = &copy;
    char refusal[TEXT];
    if (remote_action_refusal(app, h, refusal, sizeof(refusal))) { toast(app, KT_TOAST_ERROR, refusal); return; }
    if (action == KEY_INBOX_APPROVE) allow(app, h);
    else if (action == KEY_INBOX_REJECT) refuse(app, h);
    else if (!strcmp(h->waiting_reply, "answers")) answer_questions(app, h);
    else write_back(app, h);
}
