/* Tests for gallery.c with the headless driver: its three pages, motion that
 * can be turned off, the note, and the dialog. */
#define main gallery_main
#include "gallery.c"
#undef main
#include "testing.h"

static bool has(const char *text, const char *part) { return strstr(text, part) != NULL; }

static void check_at(bool passed, const char *what, int line, struct kt_test *test) {
    if (passed) return;
    fprintf(stderr, "FAIL examples/gallery_test.c:%d: %s\n%s\n", line, what, kt_test_screen(test));
    exit(1);
}
#define CHECK(condition) check_at((condition), #condition, __LINE__, test)

int main(void) {
    static struct model model;
    struct kt_options options = {0};
    struct kt_test *test;
    uint64_t stopped;
    model_init(&model);
    options.theme = &kt_theme_dark;
    options.escape_ms = 10;
    test = kt_test_new(&gallery_app, &model, 100, 28, &options);
    if (!test) return 1;
    CHECK(has(kt_test_screen(test), "design the interface") && has(kt_test_screen(test), "\xe2\x94\xbc"));
    CHECK(!has(kt_test_screen(test), "done"));
    kt_test_advance(test, STEP_MS);
    CHECK(has(kt_test_screen(test), "done"));
    kt_test_type(test, "m");
    stopped = model.motion.elapsed_ms;
    kt_test_advance(test, 5000);
    CHECK(model.motion.elapsed_ms == stopped && !model.motion.timer);
    kt_test_type(test, "k");
    CHECK(model.selected == NODES - 1);

    kt_test_type(test, "\t");
    CHECK(has(kt_test_screen(test), "What changed") && has(kt_test_screen(test), "Press e and write"));
    CHECK(has(kt_test_screen(test), "[guide](https://example.invalid)") && !has(kt_test_screen(test), "**"));
    kt_test_type(test, "equit\nit");              /* q types while the note has the keys */
    CHECK(!strcmp(model.text, "quit\nit") && kt_test_running(test));
    kt_test_type(test, "\033");
    kt_test_advance(test, 10);
    CHECK(!model.note.focused);

    kt_test_type(test, "\td");
    CHECK(has(kt_test_screen(test), "In front") && has(kt_test_screen(test), "sunken"));
    kt_test_resize(test, 20, 6);                  /* far too small: clipped, not broken */
    kt_test_type(test, "\t\t\tttq");
    CHECK(!kt_test_running(test) && kt_test_status(test) == 0);
    kt_test_free(test);
    if (print()) return 1;
    puts("gallery: pages, motion, the note and the dialog passed");
    return 0;
}
