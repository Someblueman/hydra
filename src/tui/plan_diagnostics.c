#include "plan_diagnostics.h"
#include "setup_json.h"
#include <stdlib.h>
#include <string.h>

struct summary { char *out; size_t size, used; };

static void put(struct summary *s, const char *text) {
    size_t room = s->size - 1U - s->used, n = strlen(text);
    if (n > room) n = room;
    memcpy(s->out + s->used, text, n);
    s->used += n;
    s->out[s->used] = '\0';
}

/* Appends the text of a diagnostic's member, if it has one. */
static bool put_member(struct summary *s, const struct sj_doc *doc, int diagnostic, const char *key, const char *before, const char *after) {
    char *text = sj_text_dup(doc, sj_find(doc, diagnostic, key));
    if (!text) return false;
    put(s, before); put(s, text); put(s, after);
    free(text);
    return true;
}

size_t plan_failure_summary(const char *raw, char *out, size_t size) {
    static struct sj_token tokens[8192];
    struct summary s = {out, size, 0U};
    struct sj_doc doc;
    int list, item, i;
    bool any = false;
    if (!out || size < 2U) return 0U;
    out[0] = '\0';
    if (!raw || sj_parse(&doc, raw, strlen(raw), tokens, (int)(sizeof(tokens) / sizeof(tokens[0])))) return 0U;
    list = sj_path(&doc, 0, "data.diagnostics");
    put(&s, "Validation failed; no execution occurred.");
    for (i = 0; (item = sj_item(&doc, list, i)) >= 0; i++) {
        (void)put_member(&s, &doc, item, "path", "\n- ", ": ");
        any = put_member(&s, &doc, item, "message", "", "") || any;
        (void)put_member(&s, &doc, item, "recovery", "\n  Next: ", "");
    }
    if (!any) { out[0] = '\0'; return 0U; }
    put(&s, "\n\nCompiler response:\n"); put(&s, raw);
    return s.used;
}
