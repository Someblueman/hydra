#include "kettle.h"
#include <math.h>

/* Each Braille cell stores a 2x4 pixel column. ASCII plots use whole cells. */
void kt_plot(struct kt_canvas *c, struct kt_rect r, const double *values,
             const bool *valid, size_t count, double maximum, struct kt_style style) {
    static const unsigned dots[2][4] = {{0, 1, 2, 6}, {3, 4, 5, 7}};
    int x, y;
    if (!values || !count || r.width <= 0 || r.height <= 0 ||
        !isfinite(maximum) || maximum <= 0) return;
    /* Iterate only visible cells, even for an enormous offscreen rectangle. */
    for (y = 0; y < c->height; y++) for (x = 0; x < c->width; x++) {
        int64_t dx = (int64_t)x - r.x, dy = (int64_t)y - r.y;
        unsigned bits = 0, sub, columns = c->unicode ? 2U : 1U;
        if (dx < 0 || dy < 0 || dx >= r.width || dy >= r.height) continue;
        for (sub = 0; sub < columns; sub++) {
            double position = ((double)dx * columns + sub) / ((double)r.width * columns);
            size_t sample = (size_t)(position * count);
            double level, scaled;
            int64_t pixel;
            unsigned rows = c->unicode ? 4U : 1U;
            if (sample >= count) sample = count - 1;
            if ((valid && !valid[sample]) || !isfinite(values[sample]) || values[sample] < 0) continue;
            level = values[sample] > maximum ? maximum : values[sample];
            scaled = level / maximum * ((double)r.height * rows - 1);
            pixel = (int64_t)r.height * rows - 1 - (int64_t)scaled;
            if (pixel / rows != dy) continue;
            bits |= 1U << dots[sub][pixel % rows];
        }
        if (bits) kt_put(c, x, y, c->unicode ? 0x2800U + bits : '*', style);
    }
}

/* Eighths of a cell a sample fills; whole cells where blocks cannot show. */
static int column_eighths(const struct kt_canvas *c, double value, double maximum, int height) {
    double level = value > maximum ? maximum : value;
    int eighths;
    if (!isfinite(value) || value <= 0) return 0;
    eighths = (int)(level / maximum * height * 8 + 0.5);
    if (!c->unicode) eighths = (eighths + 7) / 8 * 8;
    return eighths ? eighths : 1;
}

static void column(struct kt_canvas *c, struct kt_rect r, int eighths, struct kt_style style) {
    int x, y;
    for (y = 0; y < r.height && eighths > 0; y++, eighths -= 8) {
        uint32_t glyph = !c->unicode ? '#' : 0x2580U + (uint32_t)(eighths > 8 ? 8 : eighths);
        for (x = 0; x < r.width; x++) kt_put(c, r.x + x, r.y + r.height - 1 - y, glyph, style);
    }
}

void kt_columns(struct kt_canvas *c, struct kt_rect r, const double *values, size_t count, double maximum,
                struct kt_style style, struct kt_style last) {
    int each, gap;
    size_t i;
    if (!values || !count || r.width <= 0 || r.height <= 0 || !isfinite(maximum) || maximum <= 0) return;
    /* More samples than cells: the newest ones. */
    if (count > (size_t)r.width) { values += count - (size_t)r.width; count = (size_t)r.width; }
    each = r.width / (int)count;
    gap = each > 1;
    for (i = 0; i < count; i++)
        column(c, (struct kt_rect){r.x + (int)i * each, r.y, each - gap, r.height}, column_eighths(c, values[i], maximum, r.height),
               i + 1 == count ? last : style);
}
