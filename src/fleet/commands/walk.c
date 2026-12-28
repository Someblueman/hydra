#include "fleet/commands/commands.h"
#include <string.h>

static void walk(struct hydra_text *out, command_visit visit, const char *above, const struct command_entry *entries, const struct command_option *options) {
    for (; entries && entries->name; entries++) {
        const struct command_option *own = entries->options ? entries->options : options; struct hydra_text path = {0};
        hydra_text_format(&path, "%s %s", above, entries->name);
        if (path.failed) { out->failed = true; return; }
        visit(out, path.bytes, entries, own);
        walk(out, visit, path.bytes, entries->commands, own);
        hydra_text_free(&path);
    }
}
void commands_walk(struct hydra_text *out, command_visit visit) { walk(out, visit, "hydra", command_table, NULL); }

void text_add_escaped(struct hydra_text *out, const char *text, const char *const *special) {
    for (; *text; text++) {
        const char *const *at = special;
        while (*at && **at != *text) at += 2;
        if (*at) hydra_text_add(out, at[1]);
        else hydra_text_format(out, "%c", *text);
    }
}

const char *option_name(const char **names, size_t *length) {
    const char *name = *names + strspn(*names, " ");
    *length = strcspn(name, " "); *names = name + *length;
    return *length ? name : NULL;
}
