#include "fleet/commands/commands.h"
#include <string.h>

/* Every line of the script is one thing to offer and where. */
static const char start[] =
    "# Fish completion for hydra\n"
    "\n"
    "# The commands that have something of their own to offer, and the options\n"
    "# that take a value.\n"
    "set -g __hydra_known";
static const char functions[] =
    "\n\n"
    "# Print the command the words before the cursor name, and how many further\n"
    "# words were given to it.\n"
    "function __hydra_where\n"
    "    set -l name hydra\n"
    "    set -l given 0\n"
    "    set -l value no\n"
    "    for word in (commandline -opc)[2..-1]\n"
    "        if test $value = yes\n"
    "            set value no\n"
    "        else if string match -q -- '-*' $word\n"
    "            contains -- \"$name $word\" $__hydra_takes; and set value yes\n"
    "        else if test $given -eq 0; and contains -- \"$name $word\" $__hydra_known\n"
    "            set name \"$name $word\"\n"
    "        else\n"
    "            set given (math $given + 1)\n"
    "        end\n"
    "    end\n"
    "    echo $name\n"
    "    echo $given\n"
    "end\n"
    "function __hydra_at\n"
    "    set -l where (__hydra_where)\n"
    "    test $where[1] = \"$argv\"\n"
    "end\n"
    "function __hydra_first\n"
    "    set -l where (__hydra_where)\n"
    "    test $where[1] = \"$argv\"; and test $where[2] -eq 0\n"
    "end\n"
    "function __hydra_rest\n"
    "    set -l where (__hydra_where)\n"
    "    test $where[1] = \"$argv\"; and test $where[2] -gt 0\n"
    "end\n"
    "function __hydra_heads\n"
    "    command hydra list --json 2>/dev/null | tr '{' '\\n' | sed -n 's/.*\"branch\": \"\\([^\"]*\\)\".*/\\1/p'\n"
    "end\n"
    "function __hydra_branches\n"
    "    command git for-each-ref --format='%(refname:short)' refs/heads 2>/dev/null\n"
    "end\n"
    "function __hydra_templates\n"
    "    set -l home $HYDRA_HOME\n"
    "    test -n \"$home\"; or set home $HOME/.hydra\n"
    "    command ls $home/templates 2>/dev/null | string replace -rf '\\.ya?ml$' ''\n"
    "end\n"
    "\n"
    "complete -c hydra -f\n"
    "complete -c hydra -n '__hydra_at hydra' -s h -l help -d 'Show this help message'\n"
    "complete -c hydra -n '__hydra_at hydra' -s v -l version -d 'Show version information'\n";

static const char *const quoted[] = {"'", "\\'", "\\", "\\\\", NULL};

static void add_known(struct hydra_text *out, const char *path, const struct command_entry *entry, const struct command_option *options) {
    (void)entry; (void)options;
    hydra_text_format(out, " '%s'", path);
}
static void add_takes(struct hydra_text *out, const char *path, const struct command_entry *entry, const struct command_option *options) {
    (void)entry;
    for (; options && options->names; options++) {
        const char *names = options->names, *name; size_t length;
        while (options->value && (name = option_name(&names, &length))) hydra_text_format(out, " '%s %.*s'", path, (int)length, name);
    }
}
/* -a 'read write', -a '(__hydra_heads)', or -F for files. */
static void add_offer(struct hydra_text *out, const char *values) {
    if (*values == '@' && (!strcmp(values, "@files") || !strcmp(values, "@directories"))) {
        hydra_text_add(out, !strcmp(values, "@files") ? " -F" : " -a '(__fish_complete_directories)'");
        return;
    }
    hydra_text_add(out, " -a '");
    while (*(values += strspn(values, " "))) {
        int length = (int)strcspn(values, " ");
        hydra_text_format(out, *values == '@' ? "(__hydra_%.*s) " : "%.*s ", length - (*values == '@'), values + (*values == '@'));
        values += length;
    }
    hydra_text_add(out, "'");
}
static void add_option(struct hydra_text *out, const char *path, const struct command_option *option) {
    const char *names = option->names, *name; size_t length;
    hydra_text_format(out, "complete -c hydra -n '__hydra_at %s'", path);
    while ((name = option_name(&names, &length)))
        hydra_text_format(out, " -%c %.*s", name[1] == '-' ? 'l' : 's', (int)(length - (name[1] == '-' ? 2 : 1)), name + (name[1] == '-' ? 2 : 1));
    if (option->value) hydra_text_add(out, option->values && !strcmp(option->values, "@files") ? " -r" : " -x");
    if (option->values) add_offer(out, option->values);
    hydra_text_add(out, " -d '"); text_add_escaped(out, option->about, quoted); hydra_text_add(out, "'\n");
}
static void add_words(struct hydra_text *out, const char *path, const char *place, const char *values) {
    if (!values) return;
    hydra_text_format(out, "complete -c hydra -n '__hydra_%s %s'", place, path);
    add_offer(out, values);
    hydra_text_add(out, "\n");
}
static void add_lines(struct hydra_text *out, const char *path, const struct command_entry *entry, const struct command_option *options) {
    add_words(out, path, "first", entry->first);
    add_words(out, path, "rest", entry->rest);
    for (; options && options->names; options++) add_option(out, path, options);
}
void completion_fish(struct hydra_text *out) {
    hydra_text_add(out, start);
    commands_walk(out, add_known);
    hydra_text_add(out, "\nset -g __hydra_takes");
    commands_walk(out, add_takes);
    hydra_text_add(out, functions);
    for (const struct command_entry *entry = command_table; entry->name; entry++) {
        hydra_text_format(out, "complete -c hydra -n '__hydra_first hydra' -a %s -d '", entry->name); text_add_escaped(out, entry->about, quoted); hydra_text_add(out, "'\n");
    }
    commands_walk(out, add_lines);
}
