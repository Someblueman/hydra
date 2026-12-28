#include "markdown.h"
#include <string.h>

/* Source colouring one line at a time: enough lexing to tell comments,
 * strings, numbers and keywords apart, driven by a table of languages. */

struct language {
    const char *names;       /* blank separated, with one at each end         */
    const char *comment;     /* starts a comment to the end of the line       */
    const char *quotes;
    const char *keywords;    /* as names                                      */
};

static const struct language languages[] = {
    {" c h cc cpp hpp cxx c++ java cs ", "//", "\"'",
     " auto bool break case catch char class const continue default delete do double else enum extern false final float for "
     "goto if inline int long namespace new null NULL private protected public return short signed sizeof static struct "
     "switch template this throw true try typedef union unsigned using virtual void volatile while size_t "},
    {" js jsx ts tsx javascript typescript mjs ", "//", "\"'`",
     " any as async await boolean break case catch class const continue default delete do else export extends false finally "
     "for from function if implements import in instanceof interface let new null number of return static string super "
     "switch this throw true try type typeof undefined var void while yield "},
    {" go ", "//", "\"'`",
     " break case chan const continue default defer else error false for func go goto if import int interface map nil "
     "package range return select string struct switch true type var "},
    {" rs rust ", "//", "\"",
     " as async await break const continue crate else enum false fn for if impl in let loop match mod move mut pub ref "
     "return self Self static struct super trait true type unsafe use where while "},
    {" py python ", "#", "\"'",
     " False None True and as assert async await break class continue def del elif else except finally for from global if "
     "import in is lambda nonlocal not or pass raise return self try while with yield "},
    {" sh bash zsh shell console ", "#", "\"'",
     " break case continue do done elif else esac exec exit export fi for function if in local readonly return set shift "
     "then trap unset until while "},
    {" rb ruby ", "#", "\"'",
     " begin class def do else elsif end ensure false for if in module nil not or require rescue return self then true "
     "unless until when while yield "},
    {" yaml yml toml ini conf make makefile mk ", "#", "\"'", " true false null yes no "},
    {" json ", "", "\"", " true false null "},
    {" sql ", "--", "'",
     " ALTER AND AS BY CREATE DELETE DESC DROP FROM GROUP INDEX INSERT INTO JOIN LEFT LIMIT NOT NULL ON OR ORDER PRIMARY "
     "SELECT SET TABLE UPDATE VALUES WHERE "}};

static bool listed(const char *list, const char *word, size_t length) {
    const char *at;
    if (!length) return false;
    for (at = strchr(list, ' '); at && at[1]; at = strchr(at + 1, ' '))
        if (!strncmp(at + 1, word, length) && at[1 + length] == ' ') return true;
    return false;
}

static const struct language *language_of(const char *name) {
    size_t i;
    if (!name || strchr(name, ' ')) return NULL;
    for (i = 0; i < sizeof(languages) / sizeof(languages[0]); i++)
        if (listed(languages[i].names, name, strlen(name))) return &languages[i];
    return NULL;
}

static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool word_byte(char c) {
    return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (unsigned char)c >= 0x80;
}

/* The end of the string that opens at `at`: past its closing quote, or the
 * end of the line. */
static size_t string_end(const char *text, size_t length, size_t at) {
    char quote = text[at++];
    while (at < length && text[at] != quote) at += text[at] == '\\' ? 2 : 1;
    return at < length ? at + 1 : length;
}

/* A comment that starts here. A # inside a word ($#, a#b) starts none. */
static bool comment_at(const struct language *l, const char *text, size_t length, size_t at) {
    size_t n = strlen(l->comment);
    if (!n || at + n > length || strncmp(text + at, l->comment, n)) return false;
    return *l->comment != '#' || !at || text[at - 1] == ' ' || text[at - 1] == '\t';
}

/* The end of a comment such as this one when it opens at `at`, else 0. The
 * languages with // comments have it. One left open ends with the line. */
static size_t block_comment_end(const struct language *l, const char *text, size_t length, size_t at) {
    if (*l->comment != '/' || at + 1 >= length || text[at] != '/' || text[at + 1] != '*') return 0;
    for (at += 2; at + 1 < length; at++) if (text[at] == '*' && text[at + 1] == '/') return at + 2;
    return length;
}

/* The piece of the line that starts at `at`: its end, and its look but for a
 * keyword's (keyword_tone). */
static size_t piece(const struct language *l, const char *text, size_t length, size_t at, struct kt_style *style) {
    size_t end;
    *style = KT_INK(KT_COLOR_TEXT, 0);
    if (!l) return length;
    if (comment_at(l, text, length, at)) { *style = KT_INK(KT_COLOR_FAINT, KT_ITALIC); return length; }
    if ((end = block_comment_end(l, text, length, at)) != 0) { *style = KT_INK(KT_COLOR_FAINT, KT_ITALIC); return end; }
    end = at + 1;
    if (strchr(l->quotes, text[at])) { *style = KT_INK(KT_COLOR_WARNING, 0); return string_end(text, length, at); }
    if (!word_byte(text[at])) return end;
    while (end < length && (word_byte(text[end]) || (digit(text[at]) && text[end] == '.'))) end++;
    if (digit(text[at])) *style = KT_INK(KT_COLOR_INFO, 0);
    return end;
}

/* Blanks up to the next multiple of 4; returns the column after them. */
static int draw_tab(struct kt_canvas *canvas, struct kt_rect area, int column, struct kt_style style) {
    do if (column < area.width) kt_put(canvas, area.x + column, area.y, ' ', style); while (++column % 4);
    return column;
}

/* The columns of what lies left of the canvas; kt_put_scalar shows a control
 * character in one. */
static int hidden_width(uint32_t cp) {
    int width = kt_codepoint_width(cp);
    return width < 0 ? 1 : width;
}

/* A place in a line: the next byte and its column, and the piece it is in. */
struct place {
    const struct language *language;
    const char *text;
    size_t length, at, start, end;
    int column;
    struct kt_style style;
};

static struct place line_start(const char *text, size_t length, const char *language) {
    return (struct place){language_of(language), text, length, 0, 0, 0, 0, KT_INK(KT_COLOR_TEXT, 0)};
}

/* Looking a word up is most of the work, so it waits until one is drawn. */
static void keyword_tone(struct place *p) {
    const char *word = p->text + p->start;
    if (p->language && p->at < p->end && word_byte(*word) && !digit(*word) &&
        listed(p->language->keywords, word, p->end - p->start)) p->style = KT_INK(KT_COLOR_ACCENT, 0);
}

/* Takes the next character, to draw it or to pass over it; false at the end
 * of the line. */
static bool take(struct place *p, uint32_t *cp, bool drawn) {
    size_t used;
    if (p->at >= p->length) return false;
    if (p->at >= p->end) {
        p->start = p->at;
        p->end = piece(p->language, p->text, p->length, p->at, &p->style);
        if (drawn) keyword_tone(p);
    }
    used = kt_utf8_decode(p->text + p->at, p->length - p->at, cp);
    p->at += used;
    return used != 0;
}

/* Draws what is left of the line from p on. Nothing beyond the column after
 * the canvas's last can change a cell. */
static void draw_from(struct kt_canvas *canvas, struct kt_rect area, struct place p) {
    struct kt_rect row = {area.x, area.y, area.width, 1};
    uint32_t cp;
    keyword_tone(&p);
    while (area.x + p.column <= canvas->width && take(&p, &cp, true)) {
        int width;
        if (cp == '\t') { p.column = draw_tab(canvas, area, p.column, p.style); continue; }
        width = area.x + p.column < 0 ? hidden_width(cp) : kt_put_scalar(canvas, row, area.x + p.column, cp, p.style);
        if (width < 0) return;
        p.column += width;
    }
}

/* Moves to the first character that shows at `column` or later; a tab that
 * ends after it does. */
static void skip_to(struct place *p, int column) {
    while (p->column < column) {
        struct place next = *p;
        uint32_t cp;
        if (!take(&next, &cp, false)) return;
        next.column = cp == '\t' ? p->column + 4 - p->column % 4 : p->column + hidden_width(cp);
        if (cp == '\t' && next.column > column) return;
        *p = next;
    }
}

void kt_code_line(struct kt_canvas *canvas, struct kt_rect area, const char *text, size_t length, const char *language) {
    if (area.height > 0) draw_from(canvas, area, line_start(text, length, language));
}

void kt_code_rows(struct kt_canvas *canvas, struct kt_rect area, const char *text, size_t length, const char *language) {
    struct place p = line_start(text, length, language);
    int row;
    for (row = 0; row < area.height; row++) {
        struct kt_canvas view;
        if (!kt_canvas_view(&view, canvas, (struct kt_rect){area.x, area.y + row, area.width, 1})) return;
        skip_to(&p, row * area.width);
        draw_from(&view, (struct kt_rect){-row * area.width, 0, (row + 1) * area.width, 1}, p);
    }
}
