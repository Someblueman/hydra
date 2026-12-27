#include "fleet/messages/messages.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The exact bytes of these answers are public (docs/CONTRACTS.md), so they are
 * printed here and not by the JSON library. */
static void put_json(const char *text) {
    json_object *value = json_object_new_string(text);
    fputs(json_object_to_json_string_ext(value, JSON_C_TO_STRING_PLAIN | JSON_C_TO_STRING_NOSLASHESCAPE), stdout);
    json_object_put(value);
}
static void put_json_or_null(const char *text) { if (*text) put_json(text); else fputs("null", stdout); }
static int refuse(bool json, const char *command, const char *code, const char *message, const char *recovery) {
    if (!json) { fprintf(stderr, "Error: %s\nNext: %s\n", message, recovery); return 1; }
    printf("{\"schema_version\":1,\"ok\":false,\"command\":\"%s\",\"error\":{\"code\":\"%s\",\"message\":", command, code);
    put_json(message); fputs(",\"recovery\":", stdout); put_json(recovery); fputs("}}\n", stdout);
    return 1;
}

static void warn_without_session(const char *branch) {
    struct f_head head; char *session = f_head_of_branch(branch, &head) ? f_head_field(&head, "session") : NULL;
    if (!session || !*session) fprintf(stderr, "Warning: No active session for '%s'\n", branch);
    free(session);
}
/* The options before the branch; -1 when one lacks its value. */
static int send_options(struct message_draft *draft, int argc, char **argv) {
    int at = 0;
    for (; at < argc && (!strcmp(argv[at], "--type") || !strcmp(argv[at], "--delivery")); at += 2) {
        if (at + 1 >= argc) return -1;
        if (!strcmp(argv[at], "--type")) draft->type = argv[at + 1]; else draft->delivery = argv[at + 1];
    }
    return at;
}
static char *joined(int argc, char **argv) {
    struct hydra_text words = {0};
    for (int i = 0; i < argc; i++) hydra_text_format(&words, "%s%s", i ? " " : "", argv[i]);
    return hydra_text_take(&words);
}
/* send [--type TYPE] [--delivery inbox|safe-point] BRANCH WORD... */
static int send_command(int argc, char **argv) {
    struct message_draft draft = {.type = "note", .delivery = "inbox"};
    const char *problem; char id[MESSAGE_ID], *text, *sender; int at = send_options(&draft, argc, argv);
    if (at < 0) return refuse(false, "send", "invalid_input", "the option needs a value", "run hydra help");
    if (argc - at < 2) { fputs("Error: Target branch and message required\nUsage: hydra send <branch> <message>\n", stderr); return 1; }
    draft.target = argv[at];
    warn_without_session(draft.target);
    text = joined(argc - at - 1, argv + at + 1); sender = f_own_branch();
    draft.text = text ? text : ""; draft.sender = sender ? sender : "unknown";
    problem = message_send(&draft, id);
    if (problem) fprintf(stderr, "Error: Failed to send message: %s\n", problem);
    else printf("Message %s queued for '%s' [%s/%s]\n", id, draft.target, draft.type, draft.delivery);
    free(text); free(sender);
    return problem ? 1 : 0;
}

struct printing { bool json; size_t count; };
static bool print_message(void *context, const struct message *message) {
    struct printing *printing = context;
    printing->count++;
    if (printing->json) {
        printf("%s{\"message_id\":", printing->count > 1 ? "," : ""); put_json(message->id);
        fputs(",\"from\": ", stdout); put_json(message->sender);
        printf(", \"timestamp\": %lld, \"type\":", message->sent_at); put_json(message->type);
        fputs(",\"delivery\":", stdout); put_json(message->delivery);
        fputs(",\"target_instance\":", stdout); put_json_or_null(message->instance);
        fputs(",\"message\": ", stdout); put_json(message->text); putchar('}');
    } else if (message->described) printf("FROM %s [%s/%s]: %s\n", message->sender, message->type, message->delivery, message->text);
    else printf("FROM %s: %s\n", message->sender, message->text);
    /* A message is taken only once it is out of this process. */
    return !fflush(stdout) && !ferror(stdout);
}
static int receive(const char *branch, bool peek, bool json) {
    struct printing printing = {.json = json}; const char *problem;
    if (json) { fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"recv\",\"data\":{\"branch\":", stdout); put_json(branch); fputs(",\"messages\":[", stdout); }
    problem = message_receive(branch, peek, print_message, &printing);
    if (problem) { fprintf(stderr, "Error: the messages of '%s' could not all be received: %s\n", branch, problem); return 1; }
    if (json) puts("]}}");
    else if (!printing.count) puts("No messages");
    return 0;
}

static int only_receipts(const struct dirent *entry) { return entry->d_name[0] != '.'; }
static int by_name(const struct dirent **left, const struct dirent **right) { return strcmp((*left)->d_name, (*right)->d_name); }
struct receipt { const char *status, *updated_at, *instance; };
/* The values stay inside text, which is cut into lines. */
static struct receipt receipt_read(char *text) {
    static const char *const keys[] = {"status=", "updated_at=", "target_instance="}; const char *values[3] = {"", "", ""}; char *rest = NULL;
    for (char *line = strtok_r(text, "\n", &rest); line; line = strtok_r(NULL, "\n", &rest))
        for (size_t i = 0; i < 3; i++) if (!strncmp(line, keys[i], strlen(keys[i]))) values[i] = line + strlen(keys[i]);
    return (struct receipt){values[0], values[1], values[2]};
}
static void print_receipt(const char *directory, const char *id, bool json, size_t *count) {
    char path[F_PATH], *text = f_path(path, sizeof(path), directory, id) ? NULL : f_read(path, 65536); struct receipt receipt;
    if (!text) return;
    receipt = receipt_read(text);
    if (json) {
        printf("%s{\"message_id\":", (*count)++ ? "," : ""); put_json(id);
        fputs(",\"status\":", stdout); put_json(receipt.status);
        printf(",\"updated_at\":%lld,\"target_instance\":", strtoll(receipt.updated_at, NULL, 10)); put_json_or_null(receipt.instance); putchar('}');
    } else printf("%s %s instance=%s updated=%s\n", id, receipt.status, *receipt.instance ? receipt.instance : "unknown", *receipt.updated_at ? receipt.updated_at : "unknown");
    free(text);
}
static int receipts(const char *branch, bool json) {
    struct f_head head; char directory[F_PATH]; struct dirent **entries; int found; size_t count = 0;
    if (!f_head_of_branch(branch, &head) || f_path(directory, sizeof(directory), head.directory, "messages/receipts"))
        return refuse(json, "receipts", "state_unavailable", "no head of this project has that branch", "run hydra list");
    if (json) { fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"receipts\",\"data\":{\"branch\":", stdout); put_json(branch); fputs(",\"receipts\":[", stdout); }
    found = scandir(directory, &entries, only_receipts, by_name);
    for (int i = 0; i < found; i++) { print_receipt(directory, entries[i]->d_name, json, &count); free(entries[i]); }
    if (found >= 0) free(entries);
    if (json) puts("]}}");
    return 0;
}

struct recv_options { bool peek, json, receipts; const char *branch, *wrong; };
static bool json_flag(const char *word) { return !strcmp(word, "--json") || !strcmp(word, "-j"); }
static struct recv_options recv_options(int argc, char **argv) {
    struct recv_options options = {0};
    for (int i = 0; i < argc; i++) {
        if (json_flag(argv[i])) options.json = true;
        else if (!strcmp(argv[i], "--peek")) options.peek = true;
        else if (!strcmp(argv[i], "--receipts")) {
            options.receipts = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') options.branch = argv[++i];
        } else if (!options.wrong) options.wrong = argv[i];
    }
    return options;
}
/* recv [--peek] [--json], or recv --receipts [BRANCH] [--json] */
static int recv_command(int argc, char **argv) {
    struct recv_options options = recv_options(argc, argv); const char *tmux = getenv("TMUX"); char *own, message[256]; int status;
    if (options.wrong) {
        char wrong[128];
        (void)hydra_text_show(wrong, sizeof(wrong), options.wrong);
        if (f_format(message, sizeof(message), "%s '%s'", options.wrong[0] == '-' ? "Unknown option" : "Unexpected argument", wrong)) return 1;
        return refuse(options.json, "recv", "invalid_input", message, "run hydra recv --json");
    }
    if (options.receipts && options.branch) return receipts(options.branch, options.json);
    if (!(own = f_own_branch())) {
        if (options.receipts) return refuse(options.json, "receipts", "invalid_input", "receipt branch required outside a Hydra session", "pass hydra recv --receipts <branch> --json");
        if (!tmux || !*tmux) return refuse(options.json, "recv", "not_in_session", "Not in a Hydra session", "run inside a Hydra tmux session");
        return refuse(options.json, "recv", "state_unavailable", "Cannot determine branch for current session", "run hydra state verify");
    }
    status = options.receipts ? receipts(own, options.json) : receive(own, options.peek, options.json);
    free(own);
    return status;
}

static int ended(const char *problem) {
    if (problem) fprintf(stderr, "Error: %s\n", problem);
    return problem ? 1 : 0;
}
/* queue BRANCH TEXT SENDER TYPE DELIVERY prints the id of the new message. */
static int queue_command(int argc, char **argv) {
    char id[MESSAGE_ID]; const char *problem;
    if (argc != 5) return ended("messages queue needs a branch, text, sender, type and delivery");
    problem = message_send(&(struct message_draft){argv[0], argv[1], argv[2], argv[3], argv[4]}, id);
    if (!problem) puts(id);
    return ended(problem);
}
/* safe-point BRANCH INSTANCE BYTES prints what an agent is told at a turn's end. */
static int safe_point_command(int argc, char **argv) {
    struct hydra_text out = {0}; const char *problem; char *text, *end = NULL;
    long budget = argc == 3 ? strtol(argv[2], &end, 10) : -1;
    if (budget < 0 || budget > 65536 || *end || !*argv[2]) return ended("messages safe-point needs a branch, an instance and at most 65536 bytes");
    problem = message_safe_point(argv[0], argv[1], (size_t)budget, &out);
    if ((text = hydra_text_take(&out))) fputs(text, stdout);
    free(text);
    return ended(problem);
}
int messages_cli(int argc, char **argv) {
    if (argc >= 1 && !strcmp(argv[0], "send")) return send_command(argc - 1, argv + 1);
    if (argc >= 1 && !strcmp(argv[0], "recv")) return recv_command(argc - 1, argv + 1);
    if (argc >= 1 && !strcmp(argv[0], "queue")) return queue_command(argc - 1, argv + 1);
    if (argc >= 1 && !strcmp(argv[0], "safe-point")) return safe_point_command(argc - 1, argv + 1);
    if (argc == 2 && !strcmp(argv[0], "archive")) return ended(message_archive(argv[1]));
    return ended("use messages send, recv, queue, safe-point or archive");
}
