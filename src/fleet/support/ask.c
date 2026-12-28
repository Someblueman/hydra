#define _XOPEN_SOURCE 700
#include "fleet/support/process.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* On macOS a read goes on after signal() handlers; here it has to end. */
static void ends_reads(int number, struct sigaction *before) {
    struct sigaction now;
    if (sigaction(number, NULL, before)) return;
    now = *before; now.sa_flags &= ~SA_RESTART;
    (void)sigaction(number, &now, NULL);
}
bool f_answered_yes(void) {
    static const int numbers[] = {SIGINT, SIGTERM, SIGHUP};
    struct sigaction before[3]; char *line = NULL; size_t size = 0; bool yes;
    for (size_t i = 0; i < 3; i++) ends_reads(numbers[i], &before[i]);
    yes = getline(&line, &size, stdin) > 0 && !f_stopped;
    for (size_t i = 0; i < 3; i++) if (!f_stopped) (void)sigaction(numbers[i], &before[i], NULL);
    if (yes) line[strcspn(line, "\n")] = '\0';
    yes = yes && (!strcmp(line, "y") || !strcmp(line, "Y") || !strcmp(line, "yes") || !strcmp(line, "YES") || !strcmp(line, "Yes"));
    free(line);
    return yes;
}
