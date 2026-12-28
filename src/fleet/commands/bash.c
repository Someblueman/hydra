#include "fleet/commands/commands.h"

/* The script walks the words before the cursor along the table: path is the
 * command found so far, and options, takes, first and rest are its own. */
static const char start[] =
    "# Bash completion for hydra\n"
    "# Source this file or place it in /etc/bash_completion.d/\n"
    "\n"
    "# What a command offers: its options, those of them that take a value, and\n"
    "# what its first and its later words can be. Fails for what is no command.\n"
    "_hydra_command() {\n"
    "    case \"$1\" in\n";
static const char between[] =
    "        *) return 1 ;;\n"
    "    esac\n"
    "}\n"
    "\n"
    "# What the value of an option can be.\n"
    "_hydra_value() {\n"
    "    case \"$1\" in\n";
static const char end[] =
    "    esac\n"
    "}\n"
    "\n"
    "_hydra_heads() {\n"
    "    command hydra list --json 2>/dev/null | tr '{' '\\n' | sed -n 's/.*\"branch\": \"\\([^\"]*\\)\".*/\\1/p'\n"
    "}\n"
    "\n"
    "# Offer what fits the word at the cursor.\n"
    "_hydra_offer() {\n"
    "    local kind words=\"\" IFS=$' \\t\\n'\n"
    "    for kind in $1; do\n"
    "        case \"$kind\" in\n"
    "            @heads) words=\"$words $(_hydra_heads)\" ;;\n"
    "            @branches) words=\"$words $(git for-each-ref --format='%(refname:short)' refs/heads 2>/dev/null)\" ;;\n"
    "            @templates) words=\"$words $(command ls \"${HYDRA_HOME:-$HOME/.hydra}/templates\" 2>/dev/null | sed -n 's/\\.ya*ml$//p')\" ;;\n"
    "            @files|@directories)\n"
    "                compopt -o filenames 2>/dev/null\n"
    "                IFS=$'\\n'\n"
    "                if [[ $kind == @files ]]; then COMPREPLY=($(compgen -f -- \"$cur\")); else COMPREPLY=($(compgen -d -- \"$cur\")); fi\n"
    "                return ;;\n"
    "            *) words=\"$words $kind\" ;;\n"
    "        esac\n"
    "    done\n"
    "    COMPREPLY=($(compgen -W \"$words\" -- \"$cur\"))\n"
    "}\n"
    "\n"
    "_hydra_completion() {\n"
    "    local cur=\"${COMP_WORDS[COMP_CWORD]}\" path=hydra option=\"\" word i given=0\n"
    "    local options=\"\" takes=\"\" first=\"\" rest=\"\"\n"
    "    COMPREPLY=()\n"
    "    _hydra_command hydra\n"
    "    for ((i = 1; i < COMP_CWORD; i++)); do\n"
    "        word=\"${COMP_WORDS[i]}\"\n"
    "        if [[ -n $option ]]; then option=\"\"; continue; fi\n"
    "        case \"$word\" in\n"
    "            --) _hydra_offer @files; return 0 ;;\n"
    "            -*) if [[ \" $takes \" == *\" $word \"* ]]; then option=\"$word\"; fi ;;\n"
    "            *) if ((given == 0)) && _hydra_command \"$path $word\"; then path=\"$path $word\"; else given=$((given + 1)); fi ;;\n"
    "        esac\n"
    "    done\n"
    "    if [[ -n $option ]]; then\n"
    "        first=\"\"; _hydra_value \"$path $option\"; _hydra_offer \"$first\"\n"
    "        return 0\n"
    "    fi\n"
    "    if ((given > 0)); then first=\"$rest\"; fi\n"
    "    if [[ $cur == -* || -z $first ]]; then first=\"$options\"; fi\n"
    "    _hydra_offer \"$first\"\n"
    "}\n"
    "\n"
    "complete -F _hydra_completion hydra\n";

static void add_names(struct hydra_text *out, const struct command_option *option, bool taking) {
    for (; option && option->names; option++) if (!taking || option->value) hydra_text_format(out, "%s ", option->names);
}
static void add_case(struct hydra_text *out, const char *path, const struct command_entry *entry, const struct command_option *options) {
    hydra_text_format(out, "        '%s') options='", path);
    add_names(out, options, false);
    hydra_text_add(out, "' takes='");
    add_names(out, options, true);
    hydra_text_format(out, "' first='%s' rest='%s' ;;\n", entry->first ? entry->first : "", entry->rest ? entry->rest : "");
}
static void add_values(struct hydra_text *out, const char *path, const struct command_entry *entry, const struct command_option *options) {
    (void)entry;
    for (; options && options->names; options++) {
        const char *names = options->names, *name; size_t length; bool again = false;
        if (!options->values) continue;
        hydra_text_add(out, "        ");
        for (; (name = option_name(&names, &length)); again = true) hydra_text_format(out, "%s'%s %.*s'", again ? "|" : "", path, (int)length, name);
        hydra_text_format(out, ") first='%s' ;;\n", options->values);
    }
}
void completion_bash(struct hydra_text *out) {
    hydra_text_add(out, start);
    hydra_text_add(out, "        hydra) options='-h --help -v --version' takes='' first='");
    for (const struct command_entry *entry = command_table; entry->name; entry++) hydra_text_format(out, "%s ", entry->name);
    hydra_text_add(out, "' rest='' ;;\n");
    commands_walk(out, add_case);
    hydra_text_add(out, between);
    commands_walk(out, add_values);
    hydra_text_add(out, end);
}
