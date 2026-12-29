#ifndef HYDRA_DIFF_PAGE_H
#define HYDRA_DIFF_PAGE_H
#include "internal.h"
#include "capture.h"
#include "diff_model.h"
#include "../kettle/components.h"
/* What a head changed, a screen of its own over Work (VIEW_DIFF): its files
 * on the left, the selected one's lines on the right, and notes written on
 * lines that go to the head's agent (diff_page.c the page and its keys,
 * diff_draw.c the drawing, diff_notes.c the notes). */

#define DIFF_NOTES 64
#define DIFF_NOTE_TEXT 2048
#define DIFF_SEEN 512

/* A note on one line, found again by what the line reads when the diff is
 * read anew. line: its row now, or SIZE_MAX while the line is gone. */
struct diff_note {
    char path[SOURCE_TEXT], quote[TEXT], *text;
    bool before, sent;
    bool leaving;               /* waits to be typed into the agent's terminal */
    int number;
    size_t line;
};
struct native_diff {
    char branch[TEXT];          /* the head shown */
    char instance[TEXT];        /* whose notes these are */
    struct native_capture job;
    time_t read_at;
    struct diff *diff;          /* NULL until the first read ends */
    bool failed;                /* the last read did */
    size_t cursor, top;         /* rows of diff->lines: selected, and first shown */
    size_t file_top;
    int page_rows;              /* rows of code the last frame had */
    struct diff_note notes[DIFF_NOTES];
    size_t note_count;
    struct { char path[SOURCE_TEXT]; uint64_t revision; } seen[DIFF_SEEN];
    size_t seen_count;
    /* The note being written, on the cursor's line. */
    bool writing;
    char draft[DIFF_NOTE_TEXT];
    struct kt_textarea input;
};

/* The file of the cursor; NULL when nothing changed. */
const struct diff_file *diff_file_now(const struct native_diff *p);
/* The head shown, while Hydra still lists it. */
const struct head *diff_head(const struct app *app);

/* ---- notes --------------------------------------------------------------- */
size_t diff_note_on(const struct native_diff *p, size_t line);    /* SIZE_MAX: none */
size_t diff_notes_unsent(const struct native_diff *p);
/* Sets, replaces or (with no text) removes the note on a row. */
bool diff_note_set(struct native_diff *p, size_t line, const char *text);
/* Finds the notes' rows after a new read. A sent note goes with its line. */
void diff_notes_place(struct native_diff *p);
void diff_notes_clear(struct native_diff *p);
bool diff_file_seen(const struct native_diff *p, const struct diff_file *f);
void diff_file_toggle_seen(struct native_diff *p, const struct diff_file *f);
/* The notes and files seen, kept in the head's record until it goes. */
void diff_notes_read(struct native_diff *p, const struct head *h);
bool diff_notes_write(const struct native_diff *p, const struct head *h);
/* The unsent notes as a message to the agent; malloc'd. */
char *diff_notes_message(const struct native_diff *p);
void diff_notes_send(struct app *app);
#endif
