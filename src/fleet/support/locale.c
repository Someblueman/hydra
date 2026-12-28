#define _XOPEN_SOURCE 700
#include "fleet/support/locale.h"
#include <stdlib.h>
#include <string.h>

static char *callers;
static bool changed;

bool f_locale_c(void) {
    const char *value = getenv("LC_ALL");
    if (!changed) {
        if (value && !(callers = strdup(value))) return false;
        changed = true;
    }
    return !setenv("LC_ALL", "C", 1);
}
bool f_locale_back(void) {
    bool back = !changed || !(callers ? setenv("LC_ALL", callers, 1) : unsetenv("LC_ALL"));
    free(callers);
    callers = NULL; changed = false;
    return back;
}
