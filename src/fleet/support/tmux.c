#include "fleet/support/tmux.h"
#include <stdlib.h>
#include <string.h>

#define ANSWER_SECONDS 30

int f_tmux(struct tmux_call call, const char *input, unsigned seconds, struct f_capture *cap) {
    return f_run(tmux_argv(&call), input, input ? strlen(input) : 0, seconds, cap);
}
static bool run(struct tmux_call call, struct f_capture *cap) { return !f_tmux(call, NULL, ANSWER_SECONDS, cap) && !cap->status; }
bool terminal_do(struct tmux_call call) {
    struct f_capture cap = {0}; bool done = run(call, &cap);
    f_capture_free(&cap);
    return done;
}
bool terminal_try(struct tmux_call call, char **complaint) {
    struct f_capture cap = {0}; bool done = run(call, &cap);
    *complaint = cap.err; cap.err = NULL;
    f_capture_free(&cap);
    return done;
}
char *terminal_text(struct tmux_call call) {
    struct f_capture cap = {0}; char *out = NULL;
    if (run(call, &cap)) { out = cap.out; cap.out = NULL; }
    f_capture_free(&cap);
    return out;
}
char *terminal_ask(struct tmux_call call) {
    char *out = terminal_text(call);
    if (out) out[strcspn(out, "\n")] = '\0';
    return out;
}
