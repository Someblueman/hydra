#define _XOPEN_SOURCE 700
#include "fake_cli_support.h"
#include <stdlib.h>
#include <string.h>

char state[4096], evidence[4096], label[64];

void fresh_state(void) {
    char home[4096];
    kt_remove(state);
    kt_format(home, sizeof(home), "%s/home", state);
    kt_mkdir(home);
    setenv("HYDRA_HOME", home, 1);
}

void flag(const char *name) {
    char path[4096];
    kt_format(path, sizeof(path), "%s/%s", state, name);
    kt_write(path, "");
}

void recorded_digest(const char *path, const char *key, char *out, size_t size) {
    char mark[64], text[65536];
    const char *start;
    size_t length;
    kt_format(mark, sizeof(mark), "\"%s\":\"", key);
    kt_read(path, text, sizeof(text));
    start = strstr(text, mark);
    CHECK(start != NULL, "a recorded envelope has its digest");
    start += strlen(mark);
    length = strcspn(start, "\"");
    CHECK(length == 64 && length < size, "a recorded digest is a SHA-256");
    memcpy(out, start, length);
    out[length] = '\0';
}

bool called(const char *text) {
    char path[4096], log[65536];
    kt_format(path, sizeof(path), "%s/calls.log", state);
    kt_read(path, log, sizeof(log));
    return strstr(log, text) != NULL;
}

int calls(const char *prefix) {
    char path[4096], log[65536];
    const char *line;
    int count = 0;
    kt_format(path, sizeof(path), "%s/calls.log", state);
    kt_read(path, log, sizeof(log));
    for (line = log; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL)
        if (!strncmp(line, prefix, strlen(prefix))) count++;
    return count;
}

void capture(struct kt_session *s, const char *name) {
    char path[4096];
    /* Let an incremental repaint finish so the evidence is a whole frame. */
    kt_pump(s, .3);
    kt_format(path, sizeof(path), "%s/%s-%s.html", evidence, label, name);
    kt_save(s, path);
    kt_format(path, sizeof(path), "%s/%s-%s.txt", evidence, label, name);
    kt_write(path, kt_text(s));
}
