#define _XOPEN_SOURCE 700
#include "hydra_fixture.h"
#include <ctype.h>
#include <fcntl.h>
#include <glob.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
static struct hf_fixture *owned;
static char original_path[32768];
void hf_trim(char *text) {
    size_t n = strlen(text);
    while (n && isspace((unsigned char)text[n - 1]))
        text[--n] = 0;
}
static void quote(const char *value, char *out, size_t cap) {
    size_t at = 0;
    CHECK(cap > 2, "quote capacity");
    out[at++] = '\'';
    while (*value) {
        if (*value == '\'') {
            CHECK(at + 4 < cap, "quote capacity");
            memcpy(out + at, "'\\''", 4);
            at += 4;
        } else {
            CHECK(at + 1 < cap, "quote capacity");
            out[at++] = *value;
        }
        value++;
    }
    CHECK(at + 2 <= cap, "quote capacity");
    out[at++] = '\'';
    out[at] = 0;
}
/* Every process whose command line names the fixture's private socket is one
 * of its tmux server or clients; nothing else can name that path. */
static bool server_running(const struct hf_fixture *f) {
    char output[4096];
    const char *args[] = {"pgrep", "-f", "--", f->socket, NULL};
    return f->socket[0] && kt_command(NULL, NULL, output, sizeof(output), 10, args) == 0;
}
/* Kills the private tmux server; true once no process names its socket. */
static bool hf_server_gone(const struct hf_fixture *f) {
    char output[4096];
    const char *kill_server[] = {f->tmux, "-S", f->socket, "kill-server", NULL};
    const char *kill_rest[] = {"pkill", "-f", "--", f->socket, NULL};
    double deadline = kt_now() + 10;
    if (!f->socket[0])
        return true;
    (void)kt_command(NULL, NULL, output, sizeof(output), 10, kill_server);
    while (server_running(f) && kt_now() < deadline) {
        (void)kt_command(NULL, NULL, output, sizeof(output), 10, kill_rest);
        kt_sleep(.1);
    }
    return !server_running(f);
}
static void hf_cleanup(void) {
    if (owned)
        (void)hf_server_gone(owned);
}
void hf_finish(struct hf_fixture *f) {
    CHECK(hf_server_gone(f), "the fixture's private tmux server is gone");
    if (!getenv("HYDRA_TEST_KEEP_FIXTURE"))
        kt_remove(f->base);
}
/* A guardian outlives every exit path of the driver: success, a failed CHECK,
 * a signal or even SIGKILL close the driver's end of the pipe, and the guardian
 * then kills the private tmux server and any process started from the fixture
 * and removes the fixture directory (kept with HYDRA_TEST_KEEP_FIXTURE=1). It
 * runs in its own session so terminal signals aimed at the driver miss it. */
static const char guardian_script[] =
    "cat >/dev/null\n"
    "i=0\n"
    "while [ \"$i\" -lt 50 ]; do\n"
    "    if [ -n \"$HF_SOCKET\" ]; then \"$HF_TMUX\" -S \"$HF_SOCKET\" kill-server 2>/dev/null; fi\n"
    "    busy=0\n"
    "    for name in \"$HF_SOCKET\" \"$HF_BASE\"; do\n"
    "        [ -n \"$name\" ] || continue\n"
    "        if pgrep -f -- \"$name\" >/dev/null 2>&1; then busy=1; pkill -f -- \"$name\" 2>/dev/null; fi\n"
    "    done\n"
    "    [ \"$busy\" -eq 1 ] || break\n"
    "    i=$((i + 1))\n"
    "    sleep 0.2\n"
    "done\n"
    "[ -n \"${HYDRA_TEST_KEEP_FIXTURE:-}\" ] || rm -rf -- \"$HF_BASE\"\n";
static void guardian_child(const struct hf_fixture *f, int input) {
    int null = open("/dev/null", O_RDWR);
    if (setsid() < 0 || null < 0 || dup2(input, 0) < 0 || dup2(null, 1) < 0 || dup2(null, 2) < 0)
        _exit(125);
    if (setenv("HF_SOCKET", f->socket, 1) || setenv("HF_BASE", f->base, 1) || setenv("HF_TMUX", f->tmux, 1))
        _exit(125);
    (void)signal(SIGINT, SIG_IGN);
    (void)signal(SIGHUP, SIG_IGN);
    (void)signal(SIGTERM, SIG_IGN);
    execl("/bin/sh", "sh", "-c", guardian_script, (char *)NULL);
    _exit(127);
}
static void start_guardian(const struct hf_fixture *f) {
    int fds[2];
    pid_t pid;
    CHECK(!pipe(fds), "fixture guardian pipe");
    pid = fork();
    CHECK(pid >= 0, "fixture guardian");
    if (pid == 0) {
        close(fds[1]);
        guardian_child(f, fds[0]);
    }
    close(fds[0]);
    /* Only this driver holds the write end: children never inherit it. */
    CHECK(fcntl(fds[1], F_SETFD, FD_CLOEXEC) == 0, "fixture guardian pipe is private");
}
void hf_init(struct hf_fixture *f, const char *name, const char *repo_name, bool copied_plan,
             bool use_tmux) {
    char source[4096], path[4096], script[32768], quoted_tmux[8192], quoted_socket[8192],
        new_path[32768];
    memset(f, 0, sizeof(*f));
    kt_paths(f->root, sizeof(f->root), f->build, sizeof(f->build));
    kt_temp(f->base, sizeof(f->base), name);
    kt_format(f->repo, sizeof(f->repo), "%s/%s", f->base, repo_name);
    kt_format(f->home, sizeof(f->home), "%s/home", f->base);
    kt_format(f->hydra, sizeof(f->hydra), "%s/bin/hydra", f->root);
    kt_format(f->tui, sizeof(f->tui), "%s/hydra-tui", f->build);
    if (copied_plan) {
        kt_format(source, sizeof(source), "%s/tests/fixtures/plan/repo", f->root);
        kt_copy(source, f->repo, true);
    } else
        kt_mkdir(f->repo);
    kt_format(original_path, sizeof(original_path), "%s", getenv("PATH") ? getenv("PATH") : "");
    if (use_tmux) {
        const char *find[] = {"sh", "-c", "command -v tmux", NULL};
        CHECK(kt_command(NULL, NULL, f->tmux, sizeof(f->tmux), 5, find) == 0, "tmux available");
        hf_trim(f->tmux);
        kt_format(f->socket, sizeof(f->socket), "%s/tmux.sock", f->base);
        kt_format(path, sizeof(path), "%s/bin", f->base);
        kt_mkdir(path);
        kt_format(path, sizeof(path), "%s/bin/tmux", f->base);
        quote(f->tmux, quoted_tmux, sizeof(quoted_tmux));
        quote(f->socket, quoted_socket, sizeof(quoted_socket));
        kt_format(script, sizeof(script), "#!/bin/sh\nexec %s -S %s -f /dev/null \"$@\"\n",
                  quoted_tmux, quoted_socket);
        kt_write(path, script);
        CHECK(!chmod(path, 0755), "tmux wrapper executable");
        kt_format(new_path, sizeof(new_path), "%s/bin:%s", f->base, original_path);
        CHECK(!setenv("PATH", new_path, 1), "fixture PATH");
    }
    CHECK(!setenv("HYDRA_HOME", f->home, 1), "fixture home");
    kt_format(path, sizeof(path), "%s/hydra-fleet", f->build);
    setenv("HYDRA_FLEET_BIN", path, 1);
    setenv("HYDRA_NONINTERACTIVE", "1", 1);
    setenv("HYDRA_SKIP_AI", "1", 1);
    setenv("HYDRA_NO_SWITCH", "1", 1);
    setenv("TERM", "xterm-256color", 1);
    owned = f;
    start_guardian(f);
    CHECK(!atexit(hf_cleanup), "fixture cleanup registration");
}
const char *hf_run(struct hf_fixture *f, const char *input, int expected,
                   const char *const argv[]) {
    int status = kt_command(f->repo, input, f->output, sizeof(f->output), 60, argv);
    if (expected >= 0 && status != expected) {
        fprintf(stderr, "Fixture %s command %s: status=%d expected=%d\n%s\n", f->base, argv[0],
                status, expected, f->output);
        CHECK(false, "fixture command status");
    }
    if (expected == -2)
        CHECK(status != 0, "command must refuse");
    return f->output;
}
void hf_git_init(struct hf_fixture *f) {
    const char *init[] = {"git", "init", "-q", NULL};
    const char *name[] = {"git", "config", "user.name", "Test", NULL};
    const char *email[] = {"git", "config", "user.email", "test@example.com", NULL};
    const char *add[] = {"git", "add", ".", NULL};
    const char *commit[] = {"git", "commit", "-qm", "fixture", NULL};
    hf_run(f, NULL, 0, init);
    hf_run(f, NULL, 0, name);
    hf_run(f, NULL, 0, email);
    hf_run(f, NULL, 0, add);
    hf_run(f, NULL, 0, commit);
}
void hf_commit_init(struct hf_fixture *f) {
    const char *hydra[] = {f->hydra, "init", "--no-agent", "--trust", NULL};
    hf_git_init(f);
    hf_run(f, NULL, 0, hydra);
}
/* The default prompt names the user, host and worktree. On CI runners that
 * is long enough to wrap in a pane, which moves what a check types or reads
 * (output scrolls out of view, a typed line wraps). */
void hf_short_prompt(struct hf_fixture *f) {
    const char *list[] = {"tmux", "list-sessions", "-F", "#{session_name}", NULL};
    char sessions[4096], *line, *next;
    kt_format(sessions, sizeof(sessions), "%s", hf_run(f, NULL, 0, list));
    for (line = sessions; *line; line = next) {
        char target[300];
        next = line + strcspn(line, "\n");
        if (*next) *next++ = 0;
        if (!*line) continue;
        kt_format(target, sizeof(target), "=%s:", line);
        hf_run(f, NULL, 0, (const char *[]){"tmux", "send-keys", "-t", target, "-l", "PS1='$ '", NULL});
        hf_run(f, NULL, 0, (const char *[]){"tmux", "send-keys", "-t", target, "Enter", NULL});
    }
}
/* Started as `hydra tui` starts it. */
void hf_open(struct hf_fixture *f, struct kt_session *s) {
    const char *argv[] = {f->tui, "--hydra", f->hydra, NULL};
    kt_open_terminal(s, argv, 140, 40, f->repo);
}
void hf_glob_one(const char *pattern, char *out, size_t capacity) {
    glob_t g;
    memset(&g, 0, sizeof(g));
    CHECK(!glob(pattern, 0, NULL, &g), "matching fixture file");
    CHECK(g.gl_pathc == 1, "unique fixture file");
    kt_format(out, capacity, "%s", g.gl_pathv[0]);
    globfree(&g);
}
size_t hf_glob_count(const char *pattern) {
    glob_t g;
    int status;
    size_t count;
    memset(&g, 0, sizeof(g));
    status = glob(pattern, 0, NULL, &g);
    CHECK(status == 0 || status == GLOB_NOMATCH, "fixture glob");
    count = g.gl_pathc;
    globfree(&g);
    return count;
}
size_t hf_count(const char *text, const char *needle) {
    size_t n = 0, len = strlen(needle);
    CHECK(len, "nonempty needle");
    while ((text = strstr(text, needle)) != NULL) {
        n++;
        text += len;
    }
    return n;
}
void hf_file(struct hf_fixture *f, const char *relative, char *out, size_t capacity) {
    kt_format(out, capacity, "%s/%s", f->repo, relative);
}
bool hf_state_is(const char *run_dir, const char *expected) {
    char path[4096], value[256];
    kt_format(path, sizeof(path), "%s/state", run_dir);
    kt_read(path, value, sizeof(value));
    hf_trim(value);
    return !strcmp(value, expected);
}
bool hf_listed(struct kt_session *s, const char *text) {
    char row[512];
    int y, x;
    for (y = 0; y < s->screen.rows; y++) {
        size_t used = 0;
        for (x = 0; x < 32 && x < s->screen.cols; x++) {
            const char *cell = s->screen.cells[y * s->screen.cols + x].text;
            size_t n = strlen(cell);
            if (used + n + 1 >= sizeof(row)) break;
            memcpy(row + used, cell, n);
            used += n;
        }
        row[used] = 0;
        if (strstr(row, text)) return true;
    }
    return false;
}
void hf_until_listed(struct kt_session *s, const char *text, double seconds) {
    double deadline = kt_now() + seconds;
    while (!hf_listed(s, text) && kt_now() < deadline) kt_pump(s, .2);
    if (!hf_listed(s, text)) fprintf(stderr, "Not listed: %s\n%s\n", text, kt_text(s));
    CHECK(hf_listed(s, text), "listed in Work");
}
bool hf_dialog_bounds(struct kt_session *s, const char *title, int *top, int *left,
                      int *right) {
    int y, x;
    for (y = 0; y < s->screen.rows; y++) {
        char row[2048];
        if (!strstr(kt_row(s, y, row, sizeof(row)), title)) continue;
        for (x = 0; x < s->screen.cols && strcmp(s->screen.cells[y * s->screen.cols + x].text, "\xe2\x95\xad"); x++) {}
        *left = x;
        for (x = *left + 1; x < s->screen.cols && strcmp(s->screen.cells[y * s->screen.cols + x].text, "\xe2\x95\xae"); x++) {}
        *right = x; *top = y;
        return *left < *right && *right < s->screen.cols;
    }
    return false;
}
void hf_sizes_saved(struct kt_session *s, const char *dir, const char *name, const char *what) {
    int sizes[][2] = {{40, 10}, {80, 24}, {140, 40}};
    size_t i;
    for (i = 0; i < 3; i++) {
        kt_resize(s, sizes[i][0], sizes[i][1]);
        kt_pump(s, .3);
        CHECK(!s->screen.overflow, what);
        kt_save_sized(s, dir, name);
    }
}
void hf_import(struct kt_session *s, const char *draft, const char *policy) {
    kt_send(s, ":import\r");
    kt_until(s, "Draft JSON path", 3);
    kt_send(s, draft);
    kt_send(s, "\r");
    kt_until(s, "Policy JSON path", 3);
    kt_send(s, policy);
    kt_send(s, "\r");
}
