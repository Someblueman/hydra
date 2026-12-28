#define _XOPEN_SOURCE 700
#include "fleet/state/stage.h"
#include "fleet/support/files.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct f_stage f_stage_open(const char *directory, const char *kind) {
    struct f_stage stage = {0};
    stage.failed = f_format(stage.path, sizeof(stage.path), "%s/.%s.XXXXXX", directory, kind) || !mkdtemp(stage.path);
    if (stage.failed) *stage.path = '\0';
    return stage;
}
void f_stage_put_text(struct f_stage *stage, const char *name, const char *value, const char *end) {
    char path[F_PATH]; int file = stage->failed || f_path(path, sizeof(path), stage->path, name) ? -1 : open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (file < 0) { stage->failed = true; return; }
    if (f_write_all(file, value, strlen(value)) || f_write_all(file, end, strlen(end))) stage->failed = true;
    if (close(file)) stage->failed = true;
}
void f_stage_put(struct f_stage *stage, const char *name, const char *value) {
    if (strpbrk(value, "\r\n")) stage->failed = true;
    f_stage_put_text(stage, name, value, "\n");
}
void f_stage_put_time(struct f_stage *stage, const char *name, time_t when) {
    char text[32];
    if (f_format(text, sizeof(text), "%lld", (long long)when)) stage->failed = true; else f_stage_put(stage, name, text);
}
bool f_stage_publish(struct f_stage *stage, const char *path) {
    bool done = !stage->failed && !rename(stage->path, path);
    if (!done && *stage->path) (void)f_remove_tree(stage->path);
    return done;
}
