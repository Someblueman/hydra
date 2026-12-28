#include "fleet/commands/commands.h"
#include <string.h>

/* The script finds the command the words name, leaves only its own words, and
 * gives _arguments what the table says of it. */
static const char start[] =
    "#compdef hydra\n"
    "# Zsh completion for hydra\n"
    "\n"
    "_hydra() {\n"
    "    local -a known\n"
    "    known=(\n";
static const char after_known[] =
    "    )\n"
    "    local name=hydra\n"
    "    integer deep=1\n"
    "    while (( deep + 1 < CURRENT )) && (( ${known[(Ie)$name ${words[deep + 1]}]} )); do\n"
    "        (( deep++ ))\n"
    "        name=\"$name ${words[deep]}\"\n"
    "    done\n"
    "    words=(\"${(@)words[deep,-1]}\")\n"
    "    (( CURRENT -= deep - 1 ))\n"
    "    case $name in\n"
    "        hydra) _arguments '(- *)'{-h,--help}'[Show this help message]' '(- *)'{-v,--version}'[Show version information]' '1:command:_hydra_commands' ;;\n";
static const char after_cases[] =
    "    esac\n"
    "}\n"
    "\n"
    "_hydra_commands() {\n"
    "    local -a commands\n"
    "    commands=(\n";
static const char end[] =
    "    )\n"
    "    _describe command commands\n"
    "}\n"
    "\n"
    "# Offer words, and what the kinds @heads, @branches, ... stand for.\n"
    "_hydra_offer() {\n"
    "    local kind\n"
    "    local -a found\n"
    "    for kind in \"$@\"; do\n"
    "        case $kind in\n"
    "            @heads) found+=(${(f)\"$(command hydra list --json 2>/dev/null | tr '{' '\\n' | sed -n 's/.*\"branch\": \"\\([^\"]*\\)\".*/\\1/p')\"}) ;;\n"
    "            @branches) found+=(${(f)\"$(git for-each-ref --format='%(refname:short)' refs/heads 2>/dev/null)\"}) ;;\n"
    "            @templates) found+=(${HYDRA_HOME:-$HOME/.hydra}/templates/*.(yml|yaml)(N:t:r)) ;;\n"
    "            @files) _files; return ;;\n"
    "            @directories) _files -/; return ;;\n"
    "            *) found+=($kind) ;;\n"
    "        esac\n"
    "    done\n"
    "    compadd -a found\n"
    "}\n"
    "\n"
    "# As a file of $fpath this is the function itself; read by a shell it is not.\n"
    "if [[ $funcstack[1] == _hydra ]]; then _hydra \"$@\"; else compdef _hydra hydra; fi\n";

/* Text in single quotes, there in the brackets or the words of a description. */
static const char *const quoted[] = {"'", "'\\''", NULL};
static const char *const bracketed[] = {"'", "'\\''", "[", "\\[", "]", "\\]", NULL};
static const char *const labelled[] = {"'", "'\\''", ":", "\\:", NULL};

static void add_known(struct hydra_text *out, const char *path, const struct command_entry *entry, const struct command_option *options) {
    (void)entry; (void)options;
    hydra_text_format(out, "        '%s'\n", path);
}
static void add_offer(struct hydra_text *out, const char *values) {
    if (values) hydra_text_format(out, "{_hydra_offer %s}", values);
}
/* '(-l --layout)'{-l,--layout}'[Apply tmux layout]:layout:{...}' */
static void add_option(struct hydra_text *out, const struct command_option *option) {
    const char *names = option->names, *name; size_t length; bool two = strchr(names, ' ') != NULL, again = false;
    if (option->many) hydra_text_add(out, " '*'");
    else hydra_text_format(out, " '(%s)'", option->names);
    if (two) hydra_text_add(out, "{");
    for (; (name = option_name(&names, &length)); again = true) hydra_text_format(out, "%s%.*s", again ? "," : "", (int)length, name);
    hydra_text_add(out, two ? "}'[" : "'[");
    text_add_escaped(out, option->about, bracketed);
    hydra_text_add(out, "]");
    if (option->value) {
        hydra_text_add(out, ":"); text_add_escaped(out, option->value, labelled); hydra_text_add(out, ":");
        add_offer(out, option->values);
    }
    hydra_text_add(out, "'");
}
static void add_case(struct hydra_text *out, const char *path, const struct command_entry *entry, const struct command_option *options) {
    hydra_text_format(out, "        '%s') _arguments", path);
    for (; options && options->names; options++) add_option(out, options);
    hydra_text_add(out, " '1: :"); add_offer(out, entry->first);
    hydra_text_add(out, "' '*: :"); add_offer(out, entry->rest);
    hydra_text_add(out, "' ;;\n");
}
void completion_zsh(struct hydra_text *out) {
    hydra_text_add(out, start);
    commands_walk(out, add_known);
    hydra_text_add(out, after_known);
    commands_walk(out, add_case);
    hydra_text_add(out, after_cases);
    for (const struct command_entry *entry = command_table; entry->name; entry++) {
        hydra_text_format(out, "        '%s:", entry->name); text_add_escaped(out, entry->about, quoted); hydra_text_add(out, "'\n");
    }
    hydra_text_add(out, end);
}
