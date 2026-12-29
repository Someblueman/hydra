#ifndef HYDRA_TUI_TRANSCRIPT_MODEL_H
#define HYDRA_TUI_TRANSCRIPT_MODEL_H
#include "transcript.h"
#include "../kettle/terminal.h"
/* What a transcript keeps, for transcript.c and its test alone: every file of
 * the control centre reads transcript.h. */
#define TRANSCRIPT_COLUMNS 4096
#define TRANSCRIPT_MODEL_COLUMNS 512

/* One interpreted line of the kept document; first counts cells, and row the
 * wrapped rows before it at the width the document was laid out for. */
struct transcript_line {
    size_t first, count, row;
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
    /* The wrapped rows of the whole at width, or 0 while width is 0. */
    size_t rows;
    int width;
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
#endif
