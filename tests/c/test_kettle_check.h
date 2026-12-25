#ifndef TEST_KETTLE_CHECK_H
#define TEST_KETTLE_CHECK_H
/* Shared by the Kettle tests: a check that names its file and line and stops
 * at the first failure, and a canvas row read back as text. */
#include "kettle/kettle.h"
#include <stdio.h>
#include <stdlib.h>

static inline void check_at(bool passed, const char *what, const char *file, int line) {
    if (passed) return;
    fprintf(stderr, "FAIL %s:%d: %s\n", file, line, what);
    exit(1);
}
#define CHECK(condition) check_at((condition), #condition, __FILE__, __LINE__)

/* A row as UTF-8, trailing blanks removed, continuation cells skipped. */
static inline const char *canvas_row(const struct kt_canvas *canvas, int y) {
    static char text[4096];
    size_t used = 0;
    int x;
    for (x = 0; x < canvas->width; x++) {
        const struct kt_cell *c = &canvas->cells[y * canvas->stride + x];
        unsigned i;
        if (!c->width) continue;
        used += kt_utf8_encode(c->glyph, text + used);
        for (i = 0; i < c->combining_count; i++) used += kt_utf8_encode(c->combining[i], text + used);
    }
    while (used && text[used - 1] == ' ') used--;
    text[used] = '\0';
    return text;
}
#endif
