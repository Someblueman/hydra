#include "fleet/pull/pull.h"
#include <ctype.h>
#include <string.h>

/* How many bytes to leave out at the start of text; 0 for none. */
typedef size_t (*unwanted)(const unsigned char *text);

/* ESC [ ... letter */
static size_t sequence(const unsigned char *text) {
    size_t length = 2;
    if (text[0] != 033 || text[1] != '[') return 0;
    length += strspn((const char *)text + 2, "0123456789;:?");
    return text[length] < 128 && isalpha(text[length]) ? length + 1 : 0;
}
static size_t control(const unsigned char *text) { return (*text < 32 && *text != '\t' && *text != '\n') || *text == 127; }
static bool between(unsigned char byte, unsigned char least, unsigned char most) { return byte >= least && byte <= most; }
/* The UTF-8 of C1 controls, of zero-width and direction marks, of word joiners,
 * of the byte order mark, and of tags and variation selectors. */
static size_t invisible(const unsigned char *text) {
    if (text[0] == 0xC2 && between(text[1], 0x80, 0x9F)) return 2;
    if (text[0] == 0xE2 && text[1] == 0x80 && (between(text[2], 0x8B, 0x8F) || between(text[2], 0xA8, 0xAE))) return 3;
    if (text[0] == 0xE2 && text[1] == 0x81 && between(text[2], 0xA0, 0xAF)) return 3;
    if (text[0] == 0xEF && text[1] == 0xBB && text[2] == 0xBF) return 3;
    return text[0] == 0xF3 && text[1] == 0xA0 && between(text[2], 0x80, 0xBF) && between(text[3], 0x80, 0xBF) ? 4 : 0;
}
static bool leave_out(char *text, unwanted wrong) {
    char *out = text; bool any = false; size_t skip;
    while (*text) {
        if ((skip = wrong((const unsigned char *)text))) { text += skip; any = true; }
        else *out++ = *text++;
    }
    *out = '\0';
    return any;
}
/* What is left around a part that was taken out can form a new one. */
void pull_plain(char *text) {
    static const unwanted kinds[] = {sequence, control, invisible};
    for (bool again = true; again;) {
        again = false;
        for (size_t i = 0; i < sizeof(kinds) / sizeof(*kinds); i++) if (leave_out(text, kinds[i])) again = true;
    }
}
void pull_unescape(char *text) {
    char *out = text;
    while (*text) {
        if (*text != '\\' || !text[1]) { *out++ = *text++; continue; }
        if (text[1] != 'r') *out++ = text[1] == 'n' ? '\n' : text[1] == 't' ? '\t' : text[1];
        text += 2;
    }
    *out = '\0';
}
void pull_quote(struct hydra_text *out, const char *text) {
    while (*text) {
        size_t length = strcspn(text, "\n");
        hydra_text_format(out, "| %.*s\n", (int)length, text);
        text += length + (text[length] == '\n');
    }
}
