#ifndef HYDRA_FLEET_DEFINITION_H
#define HYDRA_FLEET_DEFINITION_H
#include "fleet/fleet.h"
#include "hydra_text.h"

/* The strict reader of workflow files, schema version 1 (docs/workflows.md).
 * It takes a small part of YAML and refuses everything else, one line at a
 * time, by the first rule that is broken. Runs keep two of its views, as
 * resolved.yml and graph.tsv, and are checked against them for as long as they
 * last: the bytes of those views must not change. */

/* The arguments of a step in the order in which views list them. argv comes
 * last and has rules of its own. */
enum { ARG_HEAD, ARG_BRANCH, ARG_GROUP, ARG_PROFILE, ARG_COMMAND, ARG_MESSAGE, ARG_NAME, ARG_BY, ARG_REASON, ARG_COMPLETION_POLICY, ARG_TIMEOUT,
    ARG_FORCE, ARG_ALLOW_SHELL, ARG_PROMPT_FILE, ARG_PROMPT_INPUT, ARG_RESULT_FILE, ARG_REQUIRES, ARG_RESUME_FROM, ARG_TASK_INPUT, ARG_SOURCE_STEP,
    ARG_TERMINAL_MODE, ARG_ARGV, ARG_COUNT };
extern const char *const definition_args[ARG_COUNT];
enum { FIELD_ID, FIELD_KIND, FIELD_NEEDS, FIELD_RETRY, FIELD_RETRY_BACKOFF, FIELD_RETRY_ON, FIELD_IDEMPOTENT, FIELD_COUNT };

/* A text is "" when the file does not give it; has_ says whether it names it. */
struct definition_step {
    char *id, *kind, *needs, *retry_on, *idempotent, *args[ARG_COUNT];
    long retry, backoff;
    bool has[FIELD_COUNT], has_arg[ARG_COUNT];
};
struct definition {
    const char *file;
    char *id, *description, *data;
    long parallelism, disk_mb, max_heads;
    struct definition_step *steps; size_t count, room;
    size_t *order;           /* the steps, each after what it needs */
    char *error;             /* what is wrong, or NULL */
    char **texts; size_t text_count, text_room;
};

/* False when the file breaks a rule; error then says which. Free either way. */
HYDRA_MUST_USE bool definition_load(struct definition *definition, const char *file);
void definition_free(struct definition *definition);

/* What can be printed of one: "normalized" (resolved.yml), "runtime"
 * (graph.tsv), "data", "identity", "terminal" (the steps that need tmux),
 * "validate" (nothing) and "dry-run". */
bool definition_mode(const char *mode);
/* The view, to free; NULL when the file is refused, which is said on standard
 * error unless quiet. */
char *definition_view(const char *file, const char *mode, bool quiet);

struct f_caller;
/* Loads a file that can be run: the data it names fits it too. Says why not.
 * Free either way. */
HYDRA_MUST_USE bool definition_ready(const struct f_caller *caller, const char *file, struct definition *definition);
/* The file that a workflow ID or path names, whole. */
HYDRA_MUST_USE bool definition_find(const struct f_caller *caller, const char *reference, char file[F_PATH]);
/* Whether the project trusts it; a file outside .hydra needs no trust. */
HYDRA_MUST_USE bool definition_trusted(const struct f_caller *caller, const char *file);

/* hydra workflow <list|show|validate|dry-run>, and "parse FILE MODE" for the
 * parts of a run that are still shell. */
int definition_command(int argc, char **argv);

/* --- for the reader's own files --- */

/* .hydra/workflows of this repository. */
HYDRA_MUST_USE bool definition_directory(const struct f_caller *caller, char directory[F_PATH]);
bool definition_regular(const char *path);

/* Notes the first broken rule; always false. */
bool definition_refuse(struct definition *definition, const char *field, const char *format, ...) HYDRA_PRINTF(3, 4);
/* The same for a part of a step, such as ".args.head". */
bool definition_refuse_step(struct definition *definition, const struct definition_step *step, const char *part, const char *format, ...) HYDRA_PRINTF(4, 5);
/* Keeps text for as long as the definition; "" without memory, which is noted. */
char *definition_keep(struct definition *definition, char *text);
bool definition_id(const char *text);
bool definition_path(const char *path);
/* Whether a comma-separated list names id. */
bool definition_names(const char *list, const char *id);
/* The rules about whole steps and how they depend on each other. */
HYDRA_MUST_USE bool definition_check(struct definition *definition);
char *definition_print(const struct definition *definition, const char *mode);
#endif
