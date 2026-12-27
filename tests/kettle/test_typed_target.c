#define _XOPEN_SOURCE 700
#include "pty_support.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* What is typed goes to the agent on screen, not to the one attached last, and
 * to no other agent when the head on screen leaves the list. Three remote
 * heads; each stand-in agent writes the lines it gets to a file of its own. */
static char dir[4096];
static const char *const HYDRA =
    "#!/bin/sh\n"
    "row() { printf 'F\\tbuilder\\t/work/project\\thead-%%s\\thead_%%s\\tinstance_%%s\\trunning\\n' \"$1\" "
    "\"$1$1$1$1$1$1$1$1$1$1$1$1$1$1$1$1\" \"$1$1$1$1$1$1$1$1$1$1$1$1$1$1$1$1$1$1$1$1\"; }\n"
    "case \"$1:$2\" in\n"
    "fleet:tui-visual-data) printf 'HYDRA_FLEET_TUI\\t3\\nT\\tbuilder\\tresponded\\t1\\t-\\treachable\\tfresh\\t-\\t-\\n'\n"
    "    [ -e '%s/gone' ] || row a\n"
    "    row b; row c ;;\n"
    "fleet:attach) for name; do case \"$name\" in head-?) break ;; esac; done\n"
    "    echo \"agent of $name\"\n"
    "    while read -r line; do echo \"$line\" >> '%s'/got-$name; echo \"$name read: $line\"; done ;;\n"
    "esac\n";

static bool got(const char *head, const char *text) {
    char path[8192], content[4096] = "";
    kt_format(path, sizeof(path), "%s/got-%s", dir, head);
    if (kt_exists(path)) kt_read(path, content, sizeof(content));
    return text ? strstr(content, text) != NULL : content[0] == '\0';
}
/* Selects the head in the list and attaches to it. */
static void attach(struct kt_session *s, const char *moves, const char *head) {
    char marker[64];
    for (; *moves; moves++) {
        char key[2] = {*moves, '\0'};
        kt_send(s, key);
        kt_pump(s, .2);
    }
    kt_send(s, "a");
    kt_format(marker, sizeof(marker), "agent of %s", head);
    kt_until(s, marker, 10);
}

int main(void) {
    struct kt_session s;
    char root[4096], build[4096], tui[8192], hydra[8192], script[16384], path[8192];
    const char *argv[] = {tui, "--fleet", NULL};
    kt_init();
    kt_paths(root, sizeof(root), build, sizeof(build));
    kt_temp(dir, sizeof(dir), "hydra-typed");
    kt_format(tui, sizeof(tui), "%s/hydra-tui", build);
    kt_format(hydra, sizeof(hydra), "%s/hydra", dir);
    kt_format(script, sizeof(script), HYDRA, dir, dir);
    kt_executable(hydra, script);
    kt_format(path, sizeof(path), "%s/home", dir);
    kt_mkdir(path);
    kt_environment("HYDRA_HOME", path);
    kt_environment("HYDRA_BIN_CMD", hydra);
    kt_open_terminal(&s, argv, 140, 40, dir);
    kt_until(&s, "head-c", 10);
    attach(&s, "jj", "head-c");
    kt_send(&s, "\035");
    kt_until(&s, "Keys go to Hydra", 10);
    attach(&s, "kk", "head-a");
    kt_send(&s, "\035");
    kt_until(&s, "Keys go to Hydra", 10);
    /* Back to the head attached first, and into its conversation with Tab. */
    kt_send(&s, "j");
    kt_pump(&s, .2);
    kt_send(&s, "j");
    kt_until(&s, "agent of head-c", 10);
    kt_send(&s, "\t");
    kt_until(&s, "typing to shell", 10);
    kt_send(&s, "for c\r");
    kt_until(&s, "head-c read: for c", 10);
    CHECK(got("head-c", "for c") && got("head-a", NULL), "the agent on screen gets the text, not the one attached last");
    /* The head being typed to disappears from the observation. */
    kt_send(&s, "\035");
    kt_until(&s, "Keys go to Hydra", 10);
    attach(&s, "kk", "head-a");
    kt_format(path, sizeof(path), "%s/gone", dir);
    kt_write(path, "");
    kt_until(&s, "is no longer listed", 30);
    kt_send(&s, "jj\r");
    kt_pump(&s, .5);
    CHECK(got("head-a", NULL) && got("head-b", NULL) && !got("head-c", "jj"), "input meant for a head that left reaches no other agent");
    kt_close(&s, NULL, 15, 143);
    kt_remove(dir);
    puts("typed text goes to the agent on screen: passed");
    return 0;
}
