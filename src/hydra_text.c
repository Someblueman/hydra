#include "hydra_text.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Room for length more bytes and the final NUL. */
static bool reserve(struct hydra_text *text, size_t length) {
    size_t needed, next;
    char *grown;
    if (text->failed) return false;
    if (length >= SIZE_MAX / 2U - text->length) { text->failed = true; return false; }
    needed = text->length + length + 1U;
    if (needed <= text->capacity) return true;
    next = needed * 2U;
    grown = realloc(text->bytes, next);
    if (!grown) { text->failed = true; return false; }
    text->bytes = grown;
    text->capacity = next;
    return true;
}

void hydra_text_add(struct hydra_text *text, const char *part) {
    size_t length = strlen(part);
    if (!reserve(text, length)) return;
    memcpy(text->bytes + text->length, part, length + 1U);
    text->length += length;
}

void hydra_text_values(struct hydra_text *text, const char *format, va_list arguments) {
    va_list again;
    int length;
    va_copy(again, arguments);
    length = vsnprintf(NULL, 0, format, again);
    va_end(again);
    if (length < 0) { text->failed = true; return; }
    if (!reserve(text, (size_t)length)) return;
    if (vsnprintf(text->bytes + text->length, (size_t)length + 1U, format, arguments) != length) text->failed = true;
    text->length += (size_t)length;
}

void hydra_text_format(struct hydra_text *text, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    hydra_text_values(text, format, arguments);
    va_end(arguments);
}

char *hydra_text_take(struct hydra_text *text) {
    char *bytes;
    if (!text->bytes) hydra_text_add(text, "");
    if (text->failed) { hydra_text_free(text); return NULL; }
    bytes = text->bytes;
    *text = (struct hydra_text){0};
    return bytes;
}

void hydra_text_free(struct hydra_text *text) {
    free(text->bytes);
    *text = (struct hydra_text){0};
}

bool hydra_text_show(char *out, size_t size, const char *value) {
    static const char mark[] = HYDRA_TEXT_CUT;
    size_t length = strlen(value), shown, keep;
    if (length < size) { memcpy(out, value, length + 1U); return true; }
    if (!size) return false;
    shown = size > 2U * sizeof(mark) ? sizeof(mark) - 1U : size > 3U ? 3U : size - 1U;
    keep = size - 1U - shown;
    while (keep && ((unsigned char)value[keep] & 0xC0U) == 0x80U) keep--;
    memcpy(out, value, keep);
    memcpy(out + keep, mark, shown);
    out[keep + shown] = '\0';
    return false;
}

bool hydra_text_copy(char *out, size_t size, const char *value) {
    size_t length = strlen(value);
    if (length >= size) { if (size) out[0] = '\0'; return false; }
    memcpy(out, value, length + 1U);
    return true;
}
