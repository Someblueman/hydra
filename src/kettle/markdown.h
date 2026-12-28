#ifndef KT_MARKDOWN_H
#define KT_MARKDOWN_H
/* Formatted text: the Markdown that agents and tools write, and source code.
 * Portable and allocation-free: the text is read where it is and laid out as
 * it is drawn, so nothing is kept between frames. */
#include "kettle.h"

/* Draws `text` wrapped to the area's width, from its row `first` on, and
 * returns how many rows it takes in all; a NULL canvas only counts them.
 *
 * Understood: headings, paragraphs (a single line break is a blank), bulleted
 * and numbered lists with indentation, quotes, rules, fenced code, and within
 * a line **bold**, *italic* and `code`, with backslash escapes. Everything
 * else, links and tables among it, shows as written: a link's address is
 * never hidden behind its text. A marker without its closing one is text. */
int kt_markdown(struct kt_canvas *canvas, struct kt_rect area, const char *text, int first);

/* One line of source code in the first row of `area`, cut at its end:
 * keywords, strings, numbers and comments in their own tones over whatever
 * surface is there. `language` is a file extension or a fence's name ("c",
 * "py", "sh", ...); NULL or one that is not known colours nothing. Each line
 * stands alone, so a block comment or a string is only recognised on the line
 * where it opens. Tabs go to the next multiple of 4. An area that begins left
 * of the canvas shows the line's later columns. */
void kt_code_line(struct kt_canvas *canvas, struct kt_rect area, const char *text, size_t length, const char *language);

/* The line wrapped at the width of `area`, over as many of its rows as it
 * needs. Tones go on from row to row, and a wide character or a tab that the
 * edge cuts is not moved: each row shows the columns kt_code_line would show
 * there. The time it takes grows with the text shown, not with the rows. */
void kt_code_rows(struct kt_canvas *canvas, struct kt_rect area, const char *text, size_t length, const char *language);

#endif
