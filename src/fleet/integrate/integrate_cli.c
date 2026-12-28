#define _XOPEN_SOURCE 700
#include "fleet/integrate/integrate.h"
#include <string.h>

static bool follows(const char *word) {
    static const char *const actions[] = {"status", "report", "cancel", "resume", "approve", "promote", "cleanup"};
    for (size_t i = 0; i < sizeof(actions) / sizeof(*actions); i++) if (!strcmp(word, actions[i])) return true;
    return false;
}
/* Takes the gates, of which there can be several, out of the words. */
static bool take_gates(struct request *request, const struct f_caller *by, int *argc, char **argv) {
    int kept = 0;
    for (int i = 0; i < *argc; i++) {
        if (strcmp(argv[i], "--gate")) { argv[kept++] = argv[i]; continue; }
        if (++i == *argc || !*argv[i] || strpbrk(argv[i], "\t\n")) return f_say_no(by, "invalid_input", "put a longer command in a script", "--gate needs a command of one line without tabs");
        if (!names_add(&request->gates, argv[i])) return f_say_failed(by);
    }
    *argc = kept;
    return true;
}
static int start(const struct f_caller *by, int argc, char **argv) {
    struct request request = {.train = !strcmp(argv[0], "train")}; int status = 1;
    const struct f_option options[] = {{.name = "--base", .text = &request.base}, {.name = "--target", .text = &request.target}, {.name = "--into", .text = &request.target}, {.name = "--dry-run", .flag = &request.preview}, {.name = "--execute", .flag = &request.execute}, {.name = NULL}};
    argc -= request.train; argv += request.train;
    if (!argc || !*argv[0]) return f_say_no(by, "invalid_input", "run hydra integrate --help", "name a workflow run, a group of heads or task:<collection>") ? 0 : 1;
    request.selector = argv[0]; argc--; argv++;
    if (!take_gates(&request, by, &argc, argv) || !f_options(by, options, argc, argv)) { f_names_free(&request.gates); return 1; }
    if (!request.base || !request.target || request.preview == request.execute) (void)f_say_no(by, "invalid_input", "run hydra integrate --help", "--base, --target, and --dry-run or --execute are required");
    else status = request.execute ? integrate_execute(by, &request) : integrate_preview(by, &request);
    f_names_free(&request.gates);
    return status;
}
int integrate_command(int argc, char **argv) {
    struct f_caller by = {.command = "integrate"};
    if (!argc) return f_say_no(&by, "invalid_input", "run hydra integrate --help", "name what to integrate, or an action") ? 0 : 1;
    if (follows(argv[0]) && argc < 2) return f_say_no(&by, "invalid_input", "see the ID that hydra integrate printed", "%s needs an integration run ID", argv[0]) ? 0 : 1;
    if (!f_caller_project(&by)) return 1;
    return follows(argv[0]) ? integrate_follow(&by, argc, argv) : start(&by, argc, argv);
}
