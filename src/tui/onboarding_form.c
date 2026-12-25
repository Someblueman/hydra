#include "internal.h"
#include "onboarding_flow.h"
/* Text fields of the selection and review forms: insertion, deletion and
 * cursor movement; the controller decides what a submitted form runs. */

struct onb_field *onb_form_fields(struct native_onboarding *s) {
    return s->screen == ONB_SCREEN_REVIEW ? s->review_fields : s->select_fields;
}

/* The bytes of the character before or after a place in the text. */
static size_t before(const char *text, size_t at) {
    size_t from = at;
    while (from && ((unsigned char)text[--from] & 0xC0U) == 0x80U) { }
    return at - from;
}

static size_t after(const char *text, size_t length, size_t at) {
    return character_length(text + at, length - at);
}

void onb_form_insert(struct native_onboarding *s, const char *bytes, size_t count) {
    struct onb_field *f = &onb_form_fields(s)[s->focus];
    size_t length = strlen(f->text), i, n;
    if (f->cursor > length) f->cursor = length;
    s->problem[0] = '\0';
    for (i = 0; i < count; i += n) {
        unsigned char c = (unsigned char)bytes[i];
        n = after(bytes, count, i);
        if (c < 32 || c == 127) continue;
        if (length + n >= sizeof(f->text)) { copy_text(s->problem, sizeof(s->problem), "This field is full; the rest was not added"); return; }
        memmove(f->text + f->cursor + n, f->text + f->cursor, length - f->cursor + 1);
        memcpy(f->text + f->cursor, bytes + i, n);
        f->cursor += n; length += n;
    }
}

static bool cursor_key(uint32_t key, const char *text, size_t *cursor, size_t length) {
    if (key == KT_KEY_LEFT) *cursor -= before(text, *cursor);
    else if (key == KT_KEY_RIGHT) *cursor += after(text, length, *cursor);
    else if (key == KT_KEY_HOME) *cursor = 0;
    else if (key == KT_KEY_END) *cursor = length;
    else return false;
    return true;
}

/* Editing keys of the focused field; false for keys the screen handles. */
bool onb_form_key(struct native_onboarding *s, const struct kt_event *e) {
    struct onb_field *f = &onb_form_fields(s)[s->focus];
    size_t length = strlen(f->text);
    if (f->cursor > length) f->cursor = length;
    if (e->key == KT_KEY_BACKSPACE || kt_event_is(e, 'h', KT_MOD_CTRL)) {
        size_t n = before(f->text, f->cursor);
        memmove(f->text + f->cursor - n, f->text + f->cursor, length - f->cursor + 1);
        f->cursor -= n;
    } else if (!cursor_key(e->key, f->text, &f->cursor, length)) {
        if (!kt_event_text(e)) return false;
        onb_form_insert(s, e->bytes, e->length);
        return true;
    }
    s->problem[0] = '\0';
    return true;
}
