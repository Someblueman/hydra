#include "fleet/waiting/waiting.h"
#include "fleet/support/json.h"
#include <string.h>

/* The bytes of a control character or, in UTF-8, a C1 control; 0 for others. */
static size_t control(const unsigned char *text) {
    if (*text < 32 || *text == 127) return *text ? 1 : 0;
    return text[0] == 0xC2 && text[1] >= 0x80 && text[1] <= 0x9F ? 2 : 0;
}
static bool between(unsigned char byte, unsigned char least, unsigned char most) { return byte >= least && byte <= most; }
/* Zero-width and direction marks. */
static size_t hidden(const unsigned char *text) {
    if (text[0] != 0xE2) return 0;
    if (text[1] == 0x80 && (between(text[2], 0x8B, 0x8F) || between(text[2], 0xAA, 0xAE))) return 3;
    return text[1] == 0x81 && between(text[2], 0xA6, 0xA9) ? 3 : 0;
}
void waiting_plain(char *text) {
    char *out = text;
    while (*text) {
        size_t skip = *text == '\n' || *text == '\t' ? 0 : control((const unsigned char *)text);
        if (!skip) skip = hidden((const unsigned char *)text);
        if (skip) { *out++ = '?'; text += skip; } else *out++ = *text++;
    }
    *out = '\0';
}
void waiting_detail(char out[164], const char *text) {
    size_t length = 0, whole = 0; bool space = false, cut = false;
    while (*text) {
        size_t skip = *text == ' ' ? 1 : control((const unsigned char *)text), bytes;
        if (skip) { space = length > 0; text += skip; continue; }
        bytes = f_utf8_sequence((const unsigned char *)text, strlen(text));
        if (!bytes) bytes = 1;
        if (length + space + bytes > 160) { cut = true; break; }
        if (space) out[length++] = ' ';
        space = false;
        memcpy(out + length, text, bytes);
        length += bytes; text += bytes;
        if (length <= 157) whole = length;
    }
    if (cut) { memcpy(out + whole, "...", 3); length = whole + 3; }
    if (!length) out[length++] = '-';
    out[length] = '\0';
}
void waiting_unescape(char *text) {
    char *out = text;
    while (*text) {
        if (*text != '\\' || !text[1]) { *out++ = *text++; continue; }
        if (text[1] == 'n') *out++ = '\n';
        else if (text[1] == 't') *out++ = '\t';
        else { if (!strchr("\"\\/", text[1])) *out++ = '\\'; *out++ = text[1]; }
        text += 2;
    }
    *out = '\0';
}
