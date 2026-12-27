#include "hydra_text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned failures;
static void check(bool condition, const char *what) {
    if (condition) return;
    fprintf(stderr, "FAIL: %s\n", what);
    failures++;
}

static void builder_cases(void) {
    struct hydra_text text = {0};
    char *whole;
    size_t i;
    whole = hydra_text_take(&text);
    check(whole && !*whole, "nothing added is an empty text, not a failure");
    free(whole);
    for (i = 0; i < 5000U; i++) hydra_text_format(&text, "%zu,", i % 10U);
    hydra_text_add(&text, "end");
    check(text.length == 10003U, "the length counts every part");
    whole = hydra_text_take(&text);
    check(whole && strlen(whole) == 10003U && !strncmp(whole, "0,1,2,", 6U) && !strcmp(whole + 9998U, "9,end"), "a long text is kept whole");
    check(!text.bytes && !text.length, "a taken text starts over");
    free(whole);
    hydra_text_add(&text, "before");
    text.failed = true;
    hydra_text_add(&text, "after");
    whole = hydra_text_take(&text);
    check(!whole && !text.failed, "a text that lost a part is not handed out");
    free(whole);
}

static void show_cases(void) {
    char wide[24], narrow[8], tiny[3];
    check(hydra_text_show(wide, sizeof(wide), "12345678901234567890123") && strlen(wide) == 23U, "a text that just fits is shown whole");
    check(!hydra_text_show(wide, sizeof(wide), "123456789012345678901234") && !strcmp(wide, "12345678901234... [cut]"), "one byte more is marked as cut");
    check(!hydra_text_show(narrow, sizeof(narrow), "abcdefgh") && !strcmp(narrow, "abcd..."), "a small field ends in dots");
    check(!hydra_text_show(narrow, sizeof(narrow), "abc\xc3\xa9" "defgh") && !strcmp(narrow, "abc..."), "a cut never splits a character");
    check(!hydra_text_show(tiny, sizeof(tiny), "abc") && !strcmp(tiny, ".."), "even the smallest field shows the cut");
}

static void copy_cases(void) {
    char name[5];
    check(hydra_text_copy(name, sizeof(name), "four") && !strcmp(name, "four"), "a name that fits is copied");
    check(!hydra_text_copy(name, sizeof(name), "fives") && !name[0], "a name that does not fit is refused, not shortened");
}

int main(void) {
    builder_cases(); show_cases(); copy_cases();
    if (failures) return 1;
    puts("Shared text: ok");
    return 0;
}
