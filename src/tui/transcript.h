#ifndef HYDRA_TUI_TRANSCRIPT_H
#define HYDRA_TUI_TRANSCRIPT_H
#include "../kettle/kettle.h"
#include "../kettle/terminal.h"
/* Read-only transcripts of captured terminal output (tmux_screen with
 * colours, provider streams, command logs). Each logical line is interpreted by a
 * kettle terminal model, so UTF-8 widths, joined emoji, SGR colors, CR/BS/TAB
 * and DEC graphics follow the attached pane exactly, while cursor movement,
 * OSC/DCS payloads and other control sequences never reach the outer terminal.
 * Lines wrap at the view width; each continuation row starts with a marker.
 * Unified diffs without their own colors get theme tones; with color disabled
 * their +/- markers remain the distinction. A document is interpreted once
 * and its lines are kept, so drawing the same text again, scrolled, wider or
 * in other colours, only lays them out. */
#define TRANSCRIPT_COLUMNS 4096
#define TRANSCRIPT_MODEL_COLUMNS 512

/* One interpreted line of the kept document; first counts cells. */
struct transcript_line {
    size_t first, count;
    struct kt_style tone;
    bool truncated;
};

/* The last document transcript_render was given, up to its last line with
 * visible content. A line's cells depend on the text alone. */
struct transcript_document {
    char *text;
    size_t length, text_room;
    struct transcript_line *lines;
    size_t line_count, line_room;
    struct kt_cell *cells;
    size_t cell_count, cell_room;
    bool valid, hints;
};

struct transcript {
    struct kt_terminal_model model;
    struct kt_cell primary[TRANSCRIPT_MODEL_COLUMNS * 2], alternate[TRANSCRIPT_MODEL_COLUMNS * 2];
    struct kt_cell line[TRANSCRIPT_COLUMNS];
    size_t count;
    bool truncated, diff;
    size_t diff_indent;
    struct transcript_document document;
};

struct transcript_layout {
    /* In: first row when not following; follow shows the newest rows, back
     * rows before them. Out: both clamped to the document. */
    size_t scroll, back;
    bool follow, color;
    /* Out: total wrapped rows, clamped scroll, and whether provider key hints
     * (for example "esc to interrupt") appear in the text. */
    size_t rows, drawn;
    bool hints;
};

struct transcript *transcript_new(void);
void transcript_free(struct transcript *t);
/* Restores default rendition and character sets before a new document. */
void transcript_reset(struct transcript *t);
/* Interprets one logical line (no LF); returns the columns it occupies. */
size_t transcript_parse(struct transcript *t, const char *text, size_t length);
/* Wrapped rows of the last parsed line at the given width (at least 1). */
size_t transcript_rows(const struct transcript *t, int width);
/* Draws wrapped rows [first, first + height) of the last parsed line into
 * rows y.. of the area; cells without their own style take tone. */
int transcript_draw(const struct transcript *t, struct kt_canvas *c, struct kt_rect area,
                    size_t first, struct kt_style tone, bool color);
/* Lays out a whole document into area: trailing blank lines are omitted,
 * unified diffs are toned and provider hints are detected. Nothing is drawn
 * when memory ran out. */
void transcript_render(struct transcript *t, struct kt_canvas *c, struct kt_rect area,
                       const char *text, size_t length, struct transcript_layout *layout);
#endif
