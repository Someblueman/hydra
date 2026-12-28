#include "fleet/waiting/waiting.h"
#include <stdlib.h>
#include <string.h>

#define MARK "\342\235\257"  /* the prompt's own */
#define RULE "\342\224\200"  /* the line above and below it */

/* The end of a colour sequence at text, or text itself. */
static const char *past_colour(const char *text) {
    size_t length;
    if (strncmp(text, "\033[", 2)) return text;
    length = 2 + strspn(text + 2, "0123456789;:");
    return text[length] == 'm' ? text + length + 1 : text;
}
static const char *past_colours(const char *text) {
    for (const char *next; (next = past_colour(text)) != text;) text = next;
    return text;
}
static bool starts(const char *line, const char *with) { return !strncmp(past_colours(line), with, strlen(with)); }
/* ESC [ code m, also with 0; before the code. */
static const char *past_code(const char *text, char code) {
    if (strncmp(text, "\033[", 2)) return NULL;
    text += 2;
    if (!strncmp(text, "0;", 2)) text += 2;
    return text[0] == code && text[1] == 'm' ? text + 2 : NULL;
}
static const char *past_reset(const char *text) {
    if (!strncmp(text, "\033[m", 3)) return text + 3;
    return strncmp(text, "\033[0m", 4) ? text : text + 4;
}
static bool blank(const char *text) {
    for (;;) {
        text = past_colours(text);
        if (*text != ' ') return !*text;
        text++;
    }
}
/* The suggestion that Claude Code shows in an empty prompt is dimmed; the cursor
 * can stand on its first character. */
static bool suggestion(const char *text) {
    const char *cursor;
    text = past_reset(text);
    if (past_code(text, '2')) return true;
    if (!(cursor = past_code(text, '7')) || !*cursor || *cursor == '\033') return false;
    for (cursor++; ((unsigned char)*cursor & 0xC0) == 0x80;) cursor++;
    return past_code(past_reset(cursor), '2') != NULL;
}
/* What follows the mark and its space, which can have a colour of its own. */
static const char *behind_mark(const char *line) {
    const char *text = past_colours(line) + strlen(MARK), *space = past_colours(text);
    if (*space == ' ') return space + 1;
    return strncmp(space, "\302\240", 2) ? text : space + 2;
}
/* The last line that starts with the mark stands under a rule and holds nothing,
 * and so do the lines below it up to the next rule. */
bool prompt_empty(const char *screen) {
    char *copy = strdup(screen), *line, *end; bool empty = false, inside = false, ruled = false;
    for (line = copy; line && *line; line = end) {
        end = line + strcspn(line, "\n");
        if (*end) *end++ = '\0';
        if (starts(line, MARK)) { const char *rest = behind_mark(line); empty = ruled && (blank(rest) || suggestion(rest)); inside = true; }
        else if (starts(line, RULE)) inside = false;
        else if (inside && !blank(line)) empty = false;
        ruled = starts(line, RULE);
    }
    free(copy);
    return empty;
}
