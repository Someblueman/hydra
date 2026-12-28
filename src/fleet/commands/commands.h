#ifndef HYDRA_FLEET_COMMANDS_H
#define HYDRA_FLEET_COMMANDS_H
#include "hydra_text.h"
#include <stdbool.h>

/* The commands of hydra, once: `hydra help`, `hydra COMMAND --help` and the
 * completions of bash, zsh and fish are all written from this table.
 *
 * What a word can be is told by a text: words to choose from ("read write"),
 * or one of the kinds "@heads", "@branches", "@templates", "@files" and
 * "@directories". NULL offers nothing. */
struct command_option {
    const char *names;  /* "-l --layout" */
    const char *value;  /* what it takes, as shown in <>; NULL: it takes nothing */
    const char *values; /* what that can be */
    const char *about;
    bool many;          /* may be given more than once */
};
#define OPTION(names, about) {names, NULL, NULL, about, false}
#define OPTION_TAKES(names, value, values, about) {names, value, values, about, false}
#define OPTION_MANY(names, value, values, about) {names, value, values, about, true}
#define OPTIONS_END {NULL, NULL, NULL, NULL, false}

struct command_entry {
    const char *name;
    const char *argument;                 /* shown after the name in the help */
    const char *about;                    /* one line; NULL for a subcommand */
    const char *more;                     /* lines of the help below it */
    const char *first, *rest;             /* what its first word and the later ones can be */
    const struct command_option *options; /* up to OPTIONS_END; a subcommand without any takes its command's */
    const struct command_entry *commands; /* the subcommands of first that take more than its options, up to one without a name */
    bool own_help;                        /* the command itself answers --help */
    bool options_in_more;                 /* more tells the options, the help does not list them */
};

extern const struct command_entry command_table[];
/* Parts of the table that have a file of their own. */
extern const struct command_entry remote_commands[], fleet_commands[], workflow_commands[], plan_commands[], epic_commands[], goal_commands[], pool_commands[], schedule_commands[], wake_commands[];

/* Calls visit for every command and subcommand with its path ("hydra", "hydra
 * remote", "hydra remote setup") and the options that count there. The path
 * "hydra" has no entry. */
typedef void (*command_visit)(struct hydra_text *out, const char *path, const struct command_entry *entry, const struct command_option *options);
void commands_walk(struct hydra_text *out, command_visit visit);
/* text with every character of special replaced by the text beside it:
 * {"'", "'\\''", NULL} makes a text safe in single quotes. */
void text_add_escaped(struct hydra_text *out, const char *text, const char *const *special);
/* The names of an option one after another: NULL after the last. */
const char *option_name(const char **names, size_t *length);

void completion_bash(struct hydra_text *out);
void completion_zsh(struct hydra_text *out);
void completion_fish(struct hydra_text *out);

/* What `hydra COMMAND --help` ends with when the command answers it itself. */
#define COMMAND_HELP_OWN 3
int help_command(int argc, char **argv);
int completion_command(int argc, char **argv);
#endif
