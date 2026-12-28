#define _XOPEN_SOURCE 700
#include "fleet/planning/planning.h"
#include "fleet/plan/plan.h"
#include "fleet/state/project.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include "fleet/support/json.h"
#include "fleet/workflow/run_status.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* What is recorded about a head's plans: decisions between several, and
 * expansions of one that ran. Neither approves or starts anything. */

#define REJECTED 8
static int say(int status, const char *problem) { fprintf(stderr, "%s\n", problem); return status; }
static bool refuse(const char *problem) { fprintf(stderr, "%s\n", problem); return false; }

/* A record is made in a hidden directory of its own, which gets its name when
 * it is whole. An interrupted one is never taken for a record. */
struct making { struct plan_head head; char directory[F_PATH], scratch[F_PATH], lock[96], now[32]; };
static bool find_place(struct making *making, const char *branch, const char *under, const char *what) {
    *making = (struct making){0};
    if (!plan_head_load(&making->head, branch)) { fprintf(stderr, "Select an existing head before %s.\n", what); return false; }
    if (strpbrk(making->head.planning, "\t\n")) return refuse("Planning paths cannot contain tabs or newlines.");
    return !f_path(making->directory, F_PATH, making->head.planning, under);
}
static bool making_open(struct making *making, const char *name, const char *operation) {
    if (f_mkdirs(making->directory) || f_format(making->now, sizeof(making->now), "%lld", (long long)time(NULL)) || f_format(making->lock, sizeof(making->lock), "head_%s", making->head.head.id)) return false;
    if (!f_lock(making->lock, operation)) return refuse("Error: another command is changing this head; try again.");
    if (plan_scratch(making->directory, name, making->scratch)) return true;
    f_unlock(making->lock);
    return false;
}
static void making_close(struct making *making) {
    if (*making->scratch) (void)f_remove_tree(making->scratch);
    f_unlock(making->lock);
}
/* False, which problem explains, when there is one of this name. */
static bool making_publish(struct making *making, const char *name, const char *problem) {
    char path[F_PATH];
    if (f_path(path, sizeof(path), making->directory, name)) return false;
    if (f_present(path) != F_MISSING) return refuse(problem);
    if (rename(making->scratch, path)) return false;
    *making->scratch = '\0';
    return true;
}
/* A good answer, to free; one that is not is printed. */
static json_object *made(int count, char **words, bool json) {
    json_object *answer = plan_cli(count, words);
    if (json_object_get_boolean(f_field(answer, "ok"))) return answer;
    fprintf(json ? stdout : stderr, "%s\n", json_object_to_json_string_ext(answer, JSON_C_TO_STRING_PLAIN));
    json_object_put(answer);
    return NULL;
}

/* --- decision record --- */

#define RECORD_USAGE "Usage: hydra workflow plan decision record <head> --select <compiled.json> <reason> [--reject <compiled.json> <reason>]... [--estimates <estimates.json>] [--json]"
/* words is what plan_cli takes: the operation, the scratch directory, the time,
 * the estimates and then each plan with its reason, the selected one first. */
enum { WORD_SCRATCH = 1, WORD_TIME, WORD_ESTIMATES, WORD_SELECTED, WORD_REASON, WORD_REJECTED };
struct choice { char *words[WORD_REJECTED + 2 * REJECTED + 1]; int count; bool json; };
static int choose(struct choice *choice, int argc, char **argv) {
    int at = 1;
    if (!argc) return say(2, RECORD_USAGE);
    *choice = (struct choice){.words = {(char *)"decision-record", [WORD_ESTIMATES] = (char *)"-"}, .count = WORD_REJECTED};
    while (at < argc) {
        const char *option = argv[at]; int left = argc - at - 1, used = 2;
        if (!strcmp(option, "--json")) { choice->json = true; used = 0; }
        else if (!strcmp(option, "--estimates") && left) { choice->words[WORD_ESTIMATES] = argv[at + 1]; used = 1; }
        else if (!strcmp(option, "--select") && left > 1 && !choice->words[WORD_SELECTED]) { choice->words[WORD_SELECTED] = argv[at + 1]; choice->words[WORD_REASON] = argv[at + 2]; }
        else if (!strcmp(option, "--reject") && left > 1) {
            if (choice->count == WORD_REJECTED + 2 * REJECTED) return say(2, "A decision records at most eight rejected alternatives.");
            choice->words[choice->count++] = argv[at + 1]; choice->words[choice->count++] = argv[at + 2];
        } else return say(2, RECORD_USAGE);
        at += used + 1;
    }
    return choice->words[WORD_SELECTED] ? 0 : say(2, RECORD_USAGE);
}
static bool decided(struct making *making, struct choice *choice, const char *branch) {
    json_object *answer, *data; char problem[768]; const char *id; bool done;
    choice->words[WORD_SCRATCH] = making->scratch; choice->words[WORD_TIME] = making->now;
    if (!f_record_make(making->scratch, "inputs") || !(answer = made(choice->count, choice->words, choice->json))) return false;
    data = f_field(answer, "data"); id = f_string(data, "decision_id");
    done = id && !f_format(problem, sizeof(problem), "Decision %s already exists for %s; identical records are kept once.", id, branch) && making_publish(making, id, problem);
    if (done && choice->json) puts(json_object_to_json_string_ext(answer, JSON_C_TO_STRING_PLAIN));
    else if (done) printf("Decision %s recorded for %s: selected %.12s, %d rejected. Reasons are recorded, not verified; no validation, approval or execution has occurred.\n",
        id, branch, f_string(data, "selected_sha256"), (choice->count - WORD_REJECTED) / 2);
    json_object_put(answer);
    return done;
}
static int record(int argc, char **argv) {
    struct making making; struct choice choice; int status = choose(&choice, argc, argv); bool done;
    if (status) return status;
    if (!find_place(&making, argv[0], "decisions", "recording or reading a planning decision") || !making_open(&making, ".decision.XXXXXX", "record planning decision")) return 1;
    done = decided(&making, &choice, argv[0]);
    making_close(&making);
    return done ? 0 : 1;
}

/* --- decision show and list --- */

static bool decision_id(const char *id) { return strlen(id) == 16 && strspn(id, "0123456789abcdef") == 16; }
static int show(int argc, char **argv) {
    struct making making; char path[F_PATH]; bool json = argc == 3 && !strcmp(argv[2], "--json");
    if (argc != 2 && !json) return say(2, "Usage: hydra workflow plan decision show <head> <decision-id> [--json]");
    if (!decision_id(argv[1])) return say(2, "Decision IDs are 16 lowercase hex characters.");
    if (!find_place(&making, argv[0], "decisions", "recording or reading a planning decision") || f_path(path, sizeof(path), making.directory, argv[1])) return 1;
    if (!f_record_directory(making.directory, argv[1])) { fprintf(stderr, "No decision %s is recorded for %s.\n", argv[1], argv[0]); return 1; }
    return plan_operation((char *const[]){(char *)(json ? "decision-show" : "decision-view"), path, argv[1], NULL});
}
static int list(int argc, char **argv) {
    struct making making; struct f_names names; char decision[F_PATH]; bool json = argc == 2 && !strcmp(argv[1], "--json"); size_t found = 0;
    if (argc != 1 && !json) return say(2, "Usage: hydra workflow plan decision list <head> [--json]");
    if (!find_place(&making, argv[0], "decisions", "recording or reading a planning decision")) return 1;
    if (json && f_present(making.directory) == F_MISSING) { puts("{\"schema_version\":1,\"ok\":true,\"command\":\"workflow plan decision list\",\"data\":{\"decisions\":[]}}"); return 0; }
    if (json) return plan_operation((char *const[]){(char *)"decision-list", making.directory, NULL});
    if (!f_names_load(&names, making.directory, "")) return 1;
    for (size_t i = 0; i < names.count; i++) {
        if (!decision_id(names.names[i]) || f_path(decision, sizeof(decision), making.directory, names.names[i]) || !f_record_file(decision, "decision.json")) continue;
        puts(names.names[i]); found++;
    }
    f_names_free(&names);
    if (!found) fprintf(stderr, "No planning decisions are recorded for %s.\n", argv[0]);
    return 0;
}
int planning_decision(const struct f_caller *by, int argc, char **argv) {
    (void)by;
    if (argc && !strcmp(argv[0], "record")) return record(argc - 1, argv + 1);
    if (argc && !strcmp(argv[0], "show")) return show(argc - 1, argv + 1);
    if (argc && !strcmp(argv[0], "list")) return list(argc - 1, argv + 1);
    return say(2, RECORD_USAGE "\n       hydra workflow plan decision list <head> [--json]\n       hydra workflow plan decision show <head> <decision-id> [--json]");
}

/* --- expand --- */

#define EXPAND_USAGE "Usage: hydra workflow plan expand <head> --run <run-id> [--proposal <expansion.json>] [--json]"
struct expansion { const char *run, *proposal; bool json; char runs[F_PATH], base[F_PATH]; };
static bool expansion_words(struct expansion *expansion, int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        const char **value = !strcmp(argv[i], "--run") ? &expansion->run : !strcmp(argv[i], "--proposal") ? &expansion->proposal : NULL;
        if (!strcmp(argv[i], "--json")) { expansion->json = true; continue; }
        if (!value || *value || ++i == argc) return false;
        *value = argv[i];
    }
    return argc > 0;
}
static int view(const struct expansion *expansion, const struct making *making, bool json) {
    return plan_operation((char *const[]){(char *)(json ? "expansion-show" : "expansion-view"), (char *)making->directory, (char *)expansion->base, (char *)expansion->runs, NULL});
}
static bool admitted(const struct expansion *expansion, struct making *making, char *root) {
    char *words[] = {(char *)"expansion-admit", making->scratch, making->directory, (char *)expansion->base, (char *)expansion->runs, (char *)expansion->proposal, root, making->now, NULL};
    json_object *answer = made(8, words, expansion->json); int round = json_object_get_int(f_field(f_field(answer, "data"), "round")); char name[32], problem[256]; bool done;
    done = answer && round > 0 && !f_format(name, sizeof(name), "round-%d", round) && !f_format(problem, sizeof(problem), "Round %d already exists for run %s; the admission was not published.", round, expansion->run) &&
        making_publish(making, name, problem);
    if (done && expansion->json) puts(json_object_to_json_string_ext(answer, JSON_C_TO_STRING_PLAIN));
    else if (done) {
        printf("Expansion round %d admitted for run %s. Nothing is approved or running: review hydra workflow plan show on its compiled.json and execute it with the exact digest below.\n", round, expansion->run);
        done = !view(expansion, making, false);
    }
    json_object_put(answer);
    return done;
}
static int admit(const struct expansion *expansion, struct making *making) {
    char root[F_PATH]; bool done;
    if (!f_project_checkout(root) || !making_open(making, ".round.XXXXXX", "admit plan expansion")) return 1;
    done = admitted(expansion, making, root);
    making_close(making);
    return done ? 0 : 1;
}
/* 0, or how the command ends. */
static int expansion_run(struct expansion *expansion, const struct f_caller *by) {
    if (!expansion->run || !f_id(expansion->run)) return f_say_no(by, "invalid_arguments", "use a run ID reported by hydra workflow plan run", "--run takes one workflow run ID") ? 0 : 2;
    if (!run_status_runs(expansion->runs, by->command, by->json) || f_path(expansion->base, F_PATH, expansion->runs, expansion->run)) return 1;
    if (f_record_directory(expansion->runs, expansion->run)) return 0;
    return f_say_no(by, "run_not_found", "expand a run created by hydra workflow plan run", "workflow run not found: %s", expansion->run) ? 0 : 1;
}
int planning_expand(const struct f_caller *caller, int argc, char **argv) {
    struct f_caller by = {.command = "workflow plan expand", .json = caller->json}; struct expansion expansion = {0}; struct making making; char under[128]; int status;
    if (!expansion_words(&expansion, argc, argv)) return say(2, EXPAND_USAGE);
    if ((status = expansion_run(&expansion, &by))) return status;
    if (f_format(under, sizeof(under), "expansions/%s", expansion.run) || !find_place(&making, argv[0], under, "admitting or reading plan expansions")) return 1;
    if (!expansion.proposal) return view(&expansion, &making, expansion.json);
    if (f_present(expansion.proposal) == F_FOUND) return admit(&expansion, &making);
    return f_say_no(&by, "invalid_arguments", "write the proposal as hydra-plan-expansion-1 JSON", "proposal file not found: %s", expansion.proposal) ? 0 : 1;
}
