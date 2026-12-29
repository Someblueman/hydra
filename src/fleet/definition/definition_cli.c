#include "fleet/definition/definition.h"
#include "fleet/state/records.h"
#include "fleet/support/caller.h"
#include "fleet/support/files.h"
#include "fleet/workflow/workflow_data.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HELP "run hydra workflow --help"

/* Whether the data manifest that the file names, if any, fits its steps. */
static bool data_checked(const char *file, const char *manifest, const char *graph) {
    char scratch[] = "/tmp/hydra-definition.XXXXXX", path[F_PATH], directory[F_PATH]; json_object *answer; bool good;
    char *argv[] = {(char *)"validate", directory, (char *)manifest, path, NULL};
    if (f_copy(directory, sizeof(directory), file) || !strrchr(directory, '/') || !mkdtemp(scratch)) return false;
    *strrchr(directory, '/') = '\0';
    answer = !f_path(path, sizeof(path), scratch, "graph.tsv") && !f_write(path, graph, strlen(graph), true) ? wd_cli(4, argv) : NULL;
    good = json_object_get_boolean(f_field(answer, "ok"));
    json_object_put(answer);
    (void)f_remove_tree(scratch);
    return good;
}
static bool data_good(const struct f_caller *caller, const char *file, const struct definition *definition) {
    char *graph; bool good;
    if (!*definition->data) return true;
    graph = definition_print(definition, "runtime"); good = graph && data_checked(file, definition->data, graph);
    free(graph);
    return good || f_say_no(caller, "invalid_data", "check declared paths, types, bounds, references and dependencies", "invalid workflow data manifest");
}
bool definition_ready(const struct f_caller *caller, const char *file, struct definition *definition) {
    if (definition_load(definition, file)) return data_good(caller, file, definition);
    fprintf(stderr, "%s\n", definition->error);
    return false;
}
static bool show(const struct f_caller *caller, const char *action, const char *file) {
    struct definition definition; char *text = NULL; bool good;
    good = definition_ready(caller, file, &definition) && (text = definition_print(&definition, !strcmp(action, "show") ? "normalized" : action));
    if (good && !strcmp(action, "validate")) printf("Valid workflow: %s\n", file);
    else if (good) fputs(text, stdout);
    free(text); definition_free(&definition);
    return good;
}
static bool identify(const char *file) {
    char *text = definition_view(file, "identity", false);
    if (text) { fputs(text, stdout); (void)fflush(stdout); }
    free(text);
    return text != NULL;
}
static bool is_definition(const char *name) {
    size_t length = strlen(name);
    return (length > 4 && !strcmp(name + length - 4, ".yml")) || (length > 5 && !strcmp(name + length - 5, ".yaml"));
}
static bool list(const struct f_caller *caller) {
    char directory[F_PATH], file[F_PATH]; struct f_names names; bool trusted = false, good = definition_directory(caller, directory) && f_names_load(&names, directory, "");
    if (!good) return false;
    /* Trust is about all of .hydra, where every one of them is: one look will do. */
    for (size_t i = 0; good && i < names.count; i++)
        if (is_definition(names.names[i]) && !f_path(file, sizeof(file), directory, names.names[i]) && definition_regular(file)) {
            trusted = trusted || definition_trusted(caller, file);
            good = trusted && identify(file);
        }
    f_names_free(&names);
    return good;
}
/* A command about one file: show, validate, dry-run, or path for its whole path. */
static bool about_file(const struct f_caller *caller, int argc, char **argv) {
    char file[F_PATH]; bool path = !strcmp(argv[0], "path");
    if (argc != 2 && !(path && argc == 3 && caller->json)) return f_say_no(caller, "invalid_arguments", HELP, "%s requires exactly one workflow ID or path", argv[0]);
    if (!definition_find(caller, argv[1], file) || !definition_trusted(caller, file)) return false;
    return path ? puts(file) >= 0 : show(caller, argv[0], file);
}
int definition_command(int argc, char **argv) {
    struct f_caller caller = {.command = "workflow", .json = f_wants_json(argc, argv)}; bool good;
    if (!argc) return 2;
    if (strcmp(argv[0], "list")) good = about_file(&caller, argc, argv);
    else good = argc == 1 ? list(&caller) : f_say_no(&caller, "invalid_arguments", HELP, "list accepts no arguments");
    return good ? 0 : 1;
}
