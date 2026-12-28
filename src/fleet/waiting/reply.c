#include "fleet/waiting/waiting.h"
#include "fleet/head/start.h"
#include "fleet/list/list.h"
#include "fleet/state/lifecycle.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/support/process.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TEXT_BYTES 32768U
#define TMUX_SECONDS 30
#define AGAIN "try again"
/* What the user wants: to see the wait, or one way to answer it. */
enum action { SHOW, ALLOW, DENY, ANSWER, SAY };
static struct reply {
    struct f_caller by;
    const char *branch, *wait, *kind;
    enum action action;
    const char **answers; size_t count;
    char *text;                      /* NULL without one */
    struct f_lifecycle state;
    struct instance instance;
    char directory[F_PATH];          /* of the request */
} reply = {.by = {.command = "reply"}};

static bool refuse(const char *code, const char *next, const char *format, ...) HYDRA_PRINTF(3, 4);
/* next: NULL for a look at what waits now. */
static bool refuse(const char *code, const char *next, const char *format, ...) {
    struct hydra_text text = {0}, look = {0}; va_list values; char *message, *shown;
    va_start(values, format); hydra_text_values(&text, format, values); va_end(values);
    hydra_text_format(&look, "run hydra reply %s to see what waits now", reply.branch);
    message = hydra_text_take(&text); shown = hydra_text_take(&look);
    (void)f_say_no(&reply.by, code, next ? next : shown ? shown : "", "%s", message ? message : code);
    free(message); free(shown);
    return false;
}
/* The next step is in the head's terminal. */
static bool refuse_there(const char *code, const char *next, const char *message) {
    struct hydra_text text = {0}; char *whole;
    hydra_text_format(&text, "%s hydra switch %s", next, reply.branch);
    whole = hydra_text_take(&text);
    (void)refuse(code, whole ? whole : next, "%s", message);
    free(whole);
    return false;
}

/* --- what waits --- */

static bool is(const char *text, const char *wanted) { return !strcmp(text, wanted); }
/* <instance>:<since>:<key> names a wait that may be over. */
static bool find_named(const struct f_head *head) {
    const char *since = strchr(reply.wait, ':'), *key = since ? strchr(since + 1, ':') : NULL; char when[32]; const char *instance = reply.state.instance;
    if (!key) return refuse("invalid_input", NULL, "'%s' is not a wait ID", reply.wait);
    if ((size_t)(since - reply.wait) != strlen(instance) || strncmp(reply.wait, instance, strlen(instance))) return refuse("stale_instance", NULL, "the agent was restarted since that question");
    if (!f_format(when, sizeof(when), "%.*s", (int)(key - since - 1), since + 1) && f_lifecycle_wait(&reply.state, head, when, key + 1)) return true;
    return refuse("wait_ended", NULL, "'%s' does not wait for that any more", reply.branch);
}
static bool load(void) {
    struct f_head head; struct f_sessions sessions; bool loaded; const struct f_waiting *waiting = &reply.state.waiting;
    if (!f_head_of_branch(reply.branch, &head)) return refuse("unknown_head", "run hydra list", "no head named '%s'", reply.branch);
    f_sessions_load(&sessions, head.project);
    loaded = f_lifecycle_load(&reply.state, &head, &sessions);
    f_sessions_free(&sessions);
    if (!loaded) return f_say_failed(&reply.by);
    if (reply.wait && !find_named(&head)) return false;
    if (!*waiting->kind) return refuse("wait_ended", NULL, "'%s' does not wait for that any more", reply.branch);
    if (!instance_of(&reply.instance, head.project, head.id, reply.state.instance) ||
        !request_directory(&reply.instance, waiting->since, is(waiting->kind, "turn") ? "turn" : waiting->key, reply.directory)) return f_say_failed(&reply.by);
    if (reply.kind && !is(reply.kind, waiting->kind)) return refuse("wait_mismatch", NULL, "'%s' waits with a %s, not a %s", reply.branch, waiting->kind, reply.kind);
    return true;
}
/* A file of the request, to free; NULL without one. */
static char *kept(const char *name) {
    char path[F_PATH];
    return f_path(path, sizeof(path), reply.directory, name) ? NULL : f_read(path, F_LIMIT);
}
/* What the agent asks, to free: the whole of it where that was kept. */
static char *asked(void) {
    char *text = kept("text");
    if (text && *text) return text;
    free(text);
    return strdup(reply.state.waiting.detail);
}

/* --- showing it --- */

/* The questions file, a line at a time: its fields are separated by tabs and
 * still escaped as in JSON. */
struct question { char *lines, *next, *field[64]; size_t fields; };
static bool next_question(struct question *q) {
    char *at = q->next;
    if (!at || !*at) return false;
    q->next = strchr(at, '\n'); if (q->next) *q->next++ = '\0';
    for (q->fields = 0; at && q->fields < sizeof(q->field) / sizeof(*q->field); q->fields++) {
        q->field[q->fields] = at;
        if ((at = strchr(at, '\t'))) *at++ = '\0';
    }
    return q->fields > 1;
}
static void show_questions(void) {
    struct question q = {0}; bool first = true;
    if (!is(reply.state.waiting.reply, "answers") || !(q.lines = q.next = kept("questions"))) return;
    for (; next_question(&q); first = false) {
        printf("%s{\"question\":\"%s\",\"multiple\":%s,\"options\":[", first ? "" : ",", q.field[1], is(q.field[0], "1") ? "true" : "false");
        for (size_t i = 2; i < q.fields; i++) printf("%s\"%s\"", i > 2 ? "," : "", q.field[i]);
        fputs("]}", stdout);
    }
    free(q.lines);
}
static void say_id(void) {
    const struct f_waiting *w = &reply.state.waiting;
    printf("%s:%s:%s", reply.state.instance, w->since, w->key);
}
static void show_json(const char *text) {
    const struct f_waiting *w = &reply.state.waiting;
    fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"reply\",\"data\":{\"id\":\"", stdout); say_id();
    printf("\",\"kind\":\"%s\",\"since\":%s,\"reply\":\"%s\",\"text\":", w->kind, w->since, w->reply); f_print_json_or_null(text);
    fputs(",\"questions\":[", stdout); show_questions(); puts("]}}");
}
static void show_text(const char *text) {
    const struct f_waiting *w = &reply.state.waiting; const char *branch = reply.branch; char *age = list_duration((long long)time(NULL) - strtoll(w->since, NULL, 10));
    printf("%s %s, since %s", branch, is(w->kind, "permission") ? "needs your permission" : is(w->kind, "question") ? "has a question for you" : "finished its turn", age ? age : "a while");
    free(age);
    printf("\n%s%s%s\nWait ID: ", *text ? "\n" : "", text, *text ? "\n" : ""); say_id(); putchar('\n');
    if (is(w->reply, "decision")) printf("Answer:  hydra reply %s --allow, or --deny [-- WHY]\n", branch);
    else if (is(w->reply, "answers")) printf("Answer:  hydra reply %s --answer <number or text>, once for each question\n", branch);
    else if (is(w->reply, "prompt")) printf("Answer:  hydra reply %s -- TEXT\n", branch);
    else printf("Answer:  in its terminal, hydra switch %s\n", branch);
}
static bool show(void) {
    char *text = asked();
    if (!text) return f_say_failed(&reply.by);
    if (reply.by.json) show_json(text); else show_text(text);
    free(text);
    return true;
}

/* --- a decision, handed to the hook that waits --- */

static bool expect(const char *mode) {
    const char *is_mode = reply.state.waiting.reply;
    if (is(is_mode, mode)) return true;
    if (is(is_mode, "decision")) return refuse("wait_mismatch", NULL, "'%s' asks for permission: answer with --allow or --deny", reply.branch);
    if (is(is_mode, "answers")) return refuse("wait_mismatch", NULL, "'%s' has a question: answer with --answer", reply.branch);
    if (is(is_mode, "prompt")) return refuse("wait_mismatch", NULL, "'%s' finished its turn: write to it with -- TEXT or --stdin", reply.branch);
    return refuse_there("terminal_only", "run", "this can only be answered in the agent's terminal");
}
static bool hand_over(struct hydra_text *decision) {
    char *whole = hydra_text_take(decision); enum handed result; const struct f_waiting *w = &reply.state.waiting;
    if (!whole) return f_say_failed(&reply.by);
    result = request_hand_over(&reply.instance, reply.directory, w->since, w->key, whole);
    free(whole);
    switch (result) {
        case HANDED: return true;
        case HANDED_TWICE: return refuse("wait_ended", NULL, "another reply is on its way; nothing was sent");
        case HANDED_BUSY: return refuse("not_delivered", AGAIN, "the agent's record is busy; nothing was sent");
        case HANDED_UNWRITTEN: return refuse("not_delivered", AGAIN, "the reply could not be written; nothing was sent");
        case HANDED_LEFT: return refuse("not_delivered", "answer in its terminal", "the agent did not take the reply; nothing was sent");
        case HANDED_UNCONFIRMED: return refuse_there("unconfirmed", "look at its terminal:", "the reply was handed over, but not confirmed");
        default: return refuse("wait_ended", NULL, "the question was answered meanwhile; nothing was sent");
    }
}
/* The input as the agent gave it, without its last brace when more follows. */
static bool add_input(struct hydra_text *out, bool open) {
    char *input = kept("input"); size_t length = input ? strlen(input) : 0;
    while (length && input[length - 1] != '}') length--;
    if (length) hydra_text_format(out, ",\"updatedInput\":%.*s", (int)(open ? length - 1 : length), input);
    free(input);
    return length;
}
static bool allow(void) {
    struct hydra_text decision = {0};
    if (!expect("decision")) return false;
    hydra_text_add(&decision, "{\"behavior\":\"allow\"");
    /* A plan is approved only with its input handed back. */
    if (strstr(reply.state.waiting.key, "/ExitPlanMode/") && !add_input(&decision, false)) { hydra_text_free(&decision); return f_say_failed(&reply.by); }
    hydra_text_add(&decision, "}");
    return hand_over(&decision);
}
/* A refusal without a text stops the agent, as No does in its terminal; with one
 * it goes on and is told why. */
static bool deny(void) {
    struct hydra_text decision = {0};
    if (!expect("decision")) return false;
    hydra_text_add(&decision, "{\"behavior\":\"deny\",\"message\":");
    f_add_json(&decision, reply.text ? reply.text : "The user refused this.");
    hydra_text_add(&decision, reply.text ? "}" : ",\"interrupt\":true}");
    return hand_over(&decision);
}

/* The option that a number between blanks stands for, up to a comma where
 * several are allowed; NULL when it is none. */
static const char *option_at(const struct question *q, const char **text, bool multiple) {
    const char *at = *text + strspn(*text, " "); size_t digits = strspn(at, "0123456789"); long number = digits && digits < 3 ? strtol(at, NULL, 10) : 0;
    at += digits; at += strspn(at, " ");
    if ((*at && !(multiple && *at == ',')) || number < 1 || (size_t)number + 2 > q->fields) return NULL;
    *text = at;
    return q->field[number + 1];
}
/* One answer as Claude Code records it: an option's number stands for its label,
 * and several numbers for several labels where the question allows that. Anything
 * else is the user's own words. */
static void add_answer(struct hydra_text *out, const struct question *q, const char *answer) {
    struct hydra_text labels = {0}; const char *at = answer, *label; char *whole;
    while ((label = option_at(q, &at, is(q->field[0], "1")))) {
        hydra_text_format(&labels, "%s%s", labels.length ? ", " : "", label);
        if (!*at++) break;
    }
    whole = hydra_text_take(&labels);
    if (label && whole) hydra_text_format(out, "\"%s\"", whole); else f_add_json(out, answer);
    free(whole);
}
static size_t lines(const char *text) {
    size_t count = 0;
    for (; text && *text; text++) count += *text == '\n';
    return count;
}
static bool answer(void) {
    struct hydra_text decision = {0}; struct question q = {0}; size_t given = 0, questions;
    if (!expect("answers")) return false;
    q.lines = q.next = kept("questions"); questions = lines(q.lines);
    if (questions != reply.count) { free(q.lines); return refuse("wait_mismatch", NULL, "the agent asks %zu question(s) and got %zu answer(s)", questions, reply.count); }
    for (size_t i = 0; i < reply.count; i++) if (!*reply.answers[i]) { free(q.lines); return refuse("invalid_input", NULL, "an answer is empty"); }
    hydra_text_add(&decision, "{\"behavior\":\"allow\"");
    if (!add_input(&decision, true)) decision.failed = true;
    hydra_text_add(&decision, ",\"answers\":{");
    for (; next_question(&q); given++) { hydra_text_format(&decision, "%s\"%s\":", given ? "," : "", q.field[1]); add_answer(&decision, &q, reply.answers[given]); }
    hydra_text_add(&decision, "}}}");
    free(q.lines);
    return hand_over(&decision);
}

/* --- a text, typed into an empty prompt --- */

static bool take_text(const char *buffer) {
    char *argv[] = {(char *)"tmux", (char *)"load-buffer", (char *)"-b", (char *)buffer, (char *)"-", NULL}; struct f_capture cap = {0};
    bool taken = !f_run(argv, reply.text, strlen(reply.text), TMUX_SECONDS, &cap) && !cap.status;
    f_capture_free(&cap);
    return taken;
}
static bool sees_prompt(const char *pane) {
    char *argv[] = {(char *)"tmux", (char *)"-u", (char *)"capture-pane", (char *)"-e", (char *)"-p", (char *)"-t", (char *)pane, NULL}; struct f_capture cap = {0};
    bool empty = !f_run(argv, NULL, 0, TMUX_SECONDS, &cap) && !cap.status && cap.out && prompt_empty(cap.out);
    f_capture_free(&cap);
    return empty;
}
/* The whole text as one paste, submitted once. False when nothing was written. */
static bool paste(const char *pane, const char *buffer) {
    char *mode = terminal_ask((const char *const[]){"display-message", "-p", "-t", pane, "#{pane_in_mode}", NULL});
    /* Keys go to a scrolled-back pane's own mode, not to the agent. */
    if (!mode || !is(mode, "0")) (void)terminal_do((const char *const[]){"send-keys", "-t", pane, "-X", "cancel", NULL});
    free(mode);
    if (!terminal_do((const char *const[]){"paste-buffer", "-p", "-r", "-d", "-b", buffer, "-t", pane, NULL})) {
        (void)terminal_do((const char *const[]){"delete-buffer", "-b", buffer, NULL});
        return false;
    }
    (void)terminal_do((const char *const[]){"send-keys", "-t", pane, "Enter", NULL});
    return true;
}
static bool type_text(const char *pane, const char *mark) {
    char buffer[64]; const struct f_waiting *w = &reply.state.waiting;
    if (!record_open(&reply.instance, w->since, w->key)) return refuse("wait_ended", NULL, "the agent works again; nothing was sent");
    if (!sees_prompt(pane)) return refuse_there("terminal_only", "run", "the agent's prompt is not empty, or shows something else; nothing was sent");
    if (f_format(buffer, sizeof(buffer), "hydra-reply-%ld", (long)getpid()) || f_mkdirs(reply.directory) || f_write(mark, "", 0, true) || !take_text(buffer))
        return refuse("not_delivered", AGAIN, "tmux did not take the text; nothing was sent");
    return paste(pane, buffer) || refuse("not_delivered", AGAIN, "tmux did not write the text; nothing was sent");
}
static bool say(void) {
    char mark[F_PATH], pane[F_TMUX_TARGET], *session; bool typed; const char *first = reply.text + strspn(reply.text, " \t\r\n");
    if (!is(reply.state.waiting.reply, "answers") && !is(reply.state.waiting.reply, "decision") && (*first == '/' || *first == '!'))
        return refuse("invalid_input", "start with a word, or type it in the terminal", "Claude Code would run a text that starts with / or ! as a command");
    if (!expect("prompt")) return false;
    session = f_head_field(&reply.instance.head, "session");
    typed = session && terminal_target(session, "0.0", pane) && !f_path(mark, sizeof(mark), reply.directory, "typed");
    free(session);
    if (!typed) return f_say_failed(&reply.by);
    if (!instance_lock(&reply.instance, "write to an agent")) return refuse("not_delivered", AGAIN, "the agent's record is busy; nothing was sent");
    typed = type_text(pane, mark);
    instance_unlock(&reply.instance);
    if (!typed) return false;
    /* The hook that reports the prompt removes this mark. The record alone would
     * not do: a turn that ends within the same second looks like the last one. */
    for (int i = 0; i < 100 && !f_stopped; i++) { if (f_present(mark) == F_MISSING) return true; f_pause(50); }
    return refuse_there("unconfirmed", "look at its terminal before you send it again:", "the text was typed, but the agent did not confirm it");
}

/* --- the words of the command --- */

static bool invalid(const char *format, const char *what) { return f_say_no(&reply.by, "invalid_input", "run hydra reply --help", format, what); }
static bool choose(enum action action) {
    if (reply.action != SHOW && !(action == ANSWER && reply.action == ANSWER)) return invalid("%s", "choose one of --allow, --deny, --answer and a text");
    reply.action = action;
    return true;
}
/* An option and its value; false when refused. An empty --wait, as from an unset
 * variable, would answer whatever waits now. */
static bool take_value(const char *option, const char *value) {
    bool answers = is(option, "--answer");
    if (!value || (!answers && !*value)) return invalid("%s requires a value", option);
    if (answers) { if (!choose(ANSWER)) return false; reply.answers[reply.count++] = value; }
    else if (is(option, "--wait")) reply.wait = value;
    else reply.kind = value;
    return true;
}
/* One word, or an option and its value; how many words, or 0 when refused. */
static int take_word(int argc, char **argv, bool *from_input) {
    static const char *const valued[] = {"--wait", "--kind", "--answer", NULL}; const char *word = argv[0];
    if (is(word, "--allow")) return choose(ALLOW);
    if (is(word, "--deny")) return choose(DENY);
    if (is(word, "--stdin")) { *from_input = true; return 1; }
    if (f_listed(valued, word)) return take_value(word, argc > 1 ? argv[1] : NULL) ? 2 : 0;
    if (word[0] == '-') return invalid("unknown option '%s'", word);
    if (reply.branch) return invalid("unexpected argument '%s'; put a text after --", word);
    reply.branch = word;
    return 1;
}
static bool take_words(int argc, char **argv, bool *from_input) {
    static const char *const kinds[] = {"permission", "question", "turn"}; bool known;
    for (int i = 0, used; i < argc; i += used) if (!(used = take_word(argc - i, argv + i, from_input))) return false;
    known = !reply.kind;
    for (size_t i = 0; !known && i < 3; i++) known = is(reply.kind, kinds[i]);
    if (!known) return invalid("%s takes permission, question or turn", "--kind");
    return (reply.branch && *reply.branch) || invalid("%s", "a branch is required");
}
/* A text that would do more than say something is refused: control characters
 * could end the paste. */
static bool text_fits(size_t length) {
    if (length > TEXT_BYTES) return refuse("invalid_input", "shorten it", "the text is longer than %u bytes", TEXT_BYTES);
    for (size_t i = 0; i < length; i++) {
        unsigned char byte = (unsigned char)reply.text[i];
        if ((byte < 32 && byte != '\n' && byte != '\t') || byte == 127) return refuse("invalid_input", "remove everything but line breaks and tabs", "the text holds control characters");
    }
    return reply.text[strspn(reply.text, " \t\n")] || refuse("invalid_input", "write something", "the text is empty");
}
static bool said_words(int argc, char **argv) {
    struct hydra_text words = {0};
    for (int i = 0; i < argc; i++) hydra_text_format(&words, "%s%s", i ? " " : "", argv[i]);
    if (!(reply.text = hydra_text_take(&words))) return f_say_failed(&reply.by);
    return text_fits(strlen(reply.text));
}
static bool said_input(void) {
    size_t length = 0;
    if (!(reply.text = calloc(1, TEXT_BYTES + 1))) return f_say_failed(&reply.by);
    return text_fits(f_read_fd(STDIN_FILENO, reply.text, TEXT_BYTES, &length) ? TEXT_BYTES + 1 : length);
}
static bool take_said(int argc, char **argv, bool from_input) {
    if (from_input && argc) return invalid("%s", "give the text after -- or with --stdin, not both");
    if (!from_input && !argc) return true;
    if (reply.action == SHOW) reply.action = SAY;
    if (reply.action == ALLOW || reply.action == ANSWER) return invalid("%s takes no text", reply.action == ALLOW ? "--allow" : "--answer");
    return from_input ? said_input() : said_words(argc, argv);
}
static void delivered(void) {
    if (reply.by.json) {
        fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"reply\",\"data\":{\"id\":\"", stdout); say_id();
        printf("\",\"kind\":\"%s\",\"delivered\":true}}\n", reply.state.waiting.kind);
        return;
    }
    printf("Sent to the agent of %s\n", reply.branch);
    /* Claude Code reports a permission given in its terminal only when the tool
     * has finished, so a reply cannot tell that it came second. */
    if (is(reply.state.waiting.reply, "decision")) puts("If the question was answered in its terminal first, that answer holds.");
}
static bool run(int argc, char **argv) {
    static bool (*const actions[])(void) = {show, allow, deny, answer, say}; int words = 0; bool from_input = false, text;
    while (words < argc && strcmp(argv[words], "--")) words++;
    text = words < argc;
    if (!take_words(words, argv, &from_input) || !take_said(text ? argc - words - 1 : 0, argv + words + text, from_input) || !load() || !actions[reply.action]()) return false;
    if (reply.action != SHOW) delivered();
    return true;
}
/* hydra reply: see what an agent waits for, and answer it. */
int reply_command(int argc, char **argv) {
    bool done;
    f_caller_json(&reply.by, &argc, argv);
    if (!(reply.answers = calloc((size_t)argc + 1, sizeof(*reply.answers)))) return 1;
    done = run(argc, argv);
    free(reply.answers); free(reply.text); f_lifecycle_free(&reply.state);
    return done ? 0 : f_stopped ? 128 + (int)f_stopped : 1;
}
