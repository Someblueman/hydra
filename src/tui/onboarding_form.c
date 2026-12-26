#include "internal.h"
#include "onboarding_flow.h"
/* Text fields of the selection and review forms; the controller decides what
 * a submitted form runs. */

static void field_init(struct onb_field *f) {
    kt_textinput_init(&f->input, f->text, sizeof(f->text));
    f->input.prompt = NULL;
}

void onb_form_init(struct native_onboarding *s) {
    int i;
    for (i = 0; i < ONB_FORM_FIELDS; i++) { field_init(&s->select_fields[i]); field_init(&s->review_fields[i]); }
}

struct onb_field *onb_form_fields(struct native_onboarding *s) {
    return s->screen == ONB_SCREEN_REVIEW ? s->review_fields : s->select_fields;
}

void onb_form_insert(struct native_onboarding *s, const char *bytes, size_t count) {
    struct kt_textinput *input = &onb_form_fields(s)[s->focus].input;
    bool fits = count < input->capacity - input->length;
    (void)kt_textinput_insert(input, bytes, count);
    copy_text(s->problem, sizeof(s->problem), fits ? "" : "This field is full; the rest was not added");
}

/* Editing keys of the focused field; false for keys the screen handles. */
bool onb_form_key(struct native_onboarding *s, const struct kt_event *e) {
    struct kt_textinput *input = &onb_form_fields(s)[s->focus].input;
    struct kt_msg msg = {.type = KT_MSG_KEY, .u.event = *e};
    if (e->key == KT_KEY_ENTER) return false;
    if (kt_event_text(e)) { onb_form_insert(s, e->bytes, e->length); return true; }
    input->focused = true;
    if (kt_textinput_update(input, &msg, NULL) == KT_TEXTINPUT_IGNORED) return false;
    s->problem[0] = '\0';
    return true;
}
