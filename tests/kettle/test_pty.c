#define _XOPEN_SOURCE 700
#include "pty_support.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static char root[4096], build[4096], demo[4096], child[4096], evidence[4096];
static void save(struct kt_session *s, const char *name) {
    char path[4096];
    kt_format(path, sizeof(path), "%s/%s", evidence, name);
    kt_save(s, path);
}
static void workspace(void) {
    struct kt_session s;
    int before;
    const char *argv[] = {demo, NULL};
    kt_open_terminal(&s, argv, 80, 24, NULL);
    kt_until(&s, "ACTIVITY", 3);
    kt_pump(&s, .1);
    CHECK(kt_pump(&s, .2) == 0, "unchanged frame emitted bytes");
    before = s.screen.clears;
    kt_send(&s, "\tjjj");
    kt_until(&s, "pane 3 / offset 3", 3);
    kt_send(&s, "\tjj");
    kt_until(&s, "pane 4 / offset 2", 3);
    CHECK(kt_contains(&s, "pane 3 / offset 3"), "independent pane scroll");
    kt_send(&s, "\t");
    kt_pump(&s, .1);
    kt_send(&s, "h");
    kt_until_gone(&s, "renderer", 3); /* the collapsed branch */
    kt_send(&s, "l");
    kt_until(&s, "renderer", 3);
    kt_send(&s, "\033[<0;19;3M\033[<32;30;3M\033[<0;30;3m");
    kt_pump(&s, .15);
    SOON(&s, !strcmp(s.screen.cells[2 * s.screen.cols + 28].text, "│"), "mouse divider position");
    CHECK(s.screen.clears == before, "incremental interaction");
    save(&s, "workspace-80x24.html");
    kt_resize(&s, 40, 10);
    kt_send(&s, "\t");
    kt_until(&s, "FOCUS", 3);
    CHECK(kt_contains(&s, "FOCUS") && kt_contains(&s, "q quit"), "small workspace controls");
    CHECK(!s.screen.overflow, "40x10 overflow");
    save(&s, "workspace-40x10.html");
    kt_resize(&s, 140, 40);
    kt_until(&s, "INSPECT", 3);
    CHECK(!s.screen.overflow, "140x40 overflow");
    save(&s, "workspace-140x40.html");
    kt_close(&s, "q", 0, 0);
    puts("PASS workspace: tree, independent scroll, focus, mouse, incremental output, three sizes, "
         "termios");
}
static void shell_test(void) {
    struct kt_session s;
    char groups[2][256], model[2][256], reported[2][256], command[8192];
    pid_t pid;
    const char *argv[] = {demo, "--shell", NULL};
    kt_open_terminal(&s, argv, 140, 40, NULL);
    kt_until(&s, "TV$ ", 3);
    kt_send(&s, "printf '\\033[31mSHELL_%s\\033[0m\\n' OK; false; printf 'STATUS:%s\\n' \"$?\"\r");
    kt_until(&s, "SHELL_OK", 3);
    kt_until(&s, "STATUS:1", 3);
    CHECK(kt_match(&s, "Child PID: ([0-9]+)", groups, 1), "shell PID");
    pid = (pid_t)atoi(groups[0]);
    kt_send(&s, "i=0; while [ $i -lt 700 ]; do printf 'HISTORY_%03d\\n' $i; i=$((i+1)); done\r");
    kt_until(&s, "HISTORY_699", 3);
    kt_until(&s, "History: 512 / 512 rows", 3);
    kt_send(&s, "\002[k");
    kt_until(&s, "offset 1", 3);
    kt_send(&s, "\002]");
    kt_send(
        &s,
        "i=0; while [ $i -lt 12 ]; do printf 'STREAM_%02d\\n' $i; i=$((i+1)); sleep 0.1; done\r");
    kt_send(&s, "\002\t");
    kt_until(&s, "FOCUS pane 4", 3);
    kt_until(&s, "STREAM_11", 3);
    kt_send(&s, "\002\t\002\t");
    kt_format(command, sizeof(command), "%s\r", child);
    kt_send(&s, command);
    kt_until(&s, "ALT_READY", 3);
    kt_until(&s, "Screen: alternate", 3);
    kt_send(&s, "x");
    kt_until(&s, "SAFE_OUTPUT", 3);
    CHECK(!strstr(s.raw, "]52;") && !strstr(s.raw, "SHOULD_NOT_ESCAPE"), "escape isolation");
    kt_resize(&s, 80, 24);
    kt_send(&s, "r");
    kt_until(&s, "SIZE:", 3);
    CHECK(kt_match(&s, "Terminal: ([0-9]+)x([0-9]+)", model, 2) &&
              kt_match(&s, "SIZE:([0-9]+):([0-9]+)", reported, 2),
          "size reports");
    CHECK(!strcmp(model[0], reported[1]) && !strcmp(model[1], reported[0]), "child/model geometry");
    save(&s, "shell-80x24.html");
    kt_resize(&s, 40, 10);
    kt_send(&s, "r");
    kt_until(&s, "SIZE:", 3);
    CHECK(!s.screen.overflow, "small shell overflow");
    save(&s, "shell-40x10.html");
    kt_resize(&s, 140, 40);
    kt_send(&s, "r");
    kt_until(&s, "ALT_READY", 3);
    save(&s, "shell-140x40.html");
    kt_send(&s, "q");
    kt_until(&s, "AFTER_ALT", 3);
    kt_send(&s, "printf 'ALT_STATUS:%s\\n' \"$?\"\r");
    kt_until(&s, "ALT_STATUS:7", 3);
    kt_send(&s, "exit 9\r");
    kt_until(&s, "exited / status 9", 3);
    CHECK(kill(pid, 0) < 0 && errno == ESRCH, "shell reaped");
    kt_close(&s, "\002q", 0, 0);
    puts("PASS shell: command status, bounded history, stream focus, alternate client, escape "
         "isolation, resize, reap");
}
/* The kill is sent before the client exits; the job ends soon after. */
static void job_stopped(const char *pid) {
    const char *ps[] = {"ps", "-o", "stat=", "-p", pid, NULL};
    const struct timespec pause = {0, 50000000L};
    char out[1024], *p;
    int tries;
    for (tries = 0;; tries++) {
        CHECK(kt_command(NULL, NULL, out, sizeof(out), 5, ps) != 127, "ps is installed");
        p = out + strspn(out, " \n");
        if (!*p || *p == 'Z') return;
        CHECK(tries < 60, "owned job stopped");
        (void)nanosleep(&pause, NULL);
    }
}
static void interrupted_job(const char *command) {
    struct kt_session s;
    char groups[1][256];
    const char *argv[] = {demo, "--shell", NULL};
    kt_open_terminal(&s, argv, 140, 40, NULL);
    kt_until(&s, "TV$ ", 3);
    kt_send(&s, command);
    kt_until_match(&s, "JOB_PID:([0-9]+)", groups, 1, 3);
    kt_close(&s, NULL, SIGTERM, 143);
    job_stopped(groups[0]);
}
static void interruption(void) {
    struct kt_session s;
    interrupted_job("sleep 30 & printf 'JOB_PID:'; jobs -p; wait\r");
    /* A shell that never passes the hangup on, and a job that ignores it. */
    interrupted_job("trap '' HUP; sleep 30 & printf 'JOB_PID:'; jobs -p; wait\r");
    {
        const char *bad[] = {demo, "--command", "/nonexistent/kettle-child", NULL};
        kt_open_terminal(&s, bad, 80, 24, NULL);
        kt_until(&s, "exited / status 127", 3);
        kt_close(&s, "\002q", 0, 0);
    }
    puts("PASS lifecycle: interruption, owned job termination, visible exec failure, termios");
}
int main(void) {
    kt_init();
    kt_paths(root, sizeof(root), build, sizeof(build));
    kt_format(demo, sizeof(demo), "%s/kettle-workspace", build);
    kt_format(child, sizeof(child), "%s/test-workspace-child", build);
    kt_format(evidence, sizeof(evidence), "%s/workspace-evidence", build);
    kt_mkdir(evidence);
    workspace();
    shell_test();
    interruption();
    return 0;
}
