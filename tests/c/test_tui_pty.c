#define _XOPEN_SOURCE 700
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/times.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

struct session {
    pid_t pid;
    int master;
    int slave;
    struct termios original;
    bool slow_output;
    /* A persistent terminal emulator so markers are found on the reconstructed
     * screen even when the incremental presenter never re-streams unchanged text. */
    void *screen;
};

static int tests;
/* This program's own path: fixtures start it again as their child. */
static const char *test_program;
static int failures;
static long long monotonic_ms(void);
static int open_session(struct session *, const char *, const char *, const char *, unsigned short, unsigned short);
static bool wait_for_selected(struct session *session, const char *text, long timeout_ms);
static bool wait_for_raw(struct session *);
static bool wait_for_model(struct session *);
static bool wait_for_marker(struct session *, const char *, long);
static bool wait_for_marker_capture(struct session *, const char *, long, char *, size_t *);
static int wait_for_exit(struct session *);
static void close_session(struct session *);
static bool terminal_restored(struct session *);
static bool wait_for_screen_text(struct session *, const char *, int, int, long);
static bool wait_for_attention_order(struct session *);
static bool screen_row_order(struct session *, const char *, const char *);
static ssize_t read_marker_output(struct session *, char *, size_t);
static void drain_start_output(struct session *);
static void session_feed(struct session *, const char *, size_t);
static void session_drain(struct session *);
static bool session_visible(struct session *, const char *);
static bool measure_unsigned(const char *value, unsigned *result) {
    char *end; unsigned long parsed;
    if (!value || !*value) return false;
    errno=0; parsed=strtoul(value,&end,10);
    if (errno || *end || parsed>1000000UL) return false;
    *result=(unsigned)parsed; return true;
}

static bool result(bool ok, const char *message) {
    tests++;
    if (ok) printf("[PASS] %s\n", message);
    else { printf("[FAIL] %s\n", message); failures++; }
    return ok;
}

static void sleep_ms(long milliseconds) {
    struct timespec delay;
    delay.tv_sec = milliseconds / 1000L;
    delay.tv_nsec = (milliseconds % 1000L) * 1000000L;
    while (nanosleep(&delay, &delay) != 0 && errno == EINTR) { }
}

static bool marker_file_exists(const char *path) {
    struct stat status;
    return path != NULL && stat(path, &status) == 0;
}

static bool write_marker_file(const char *path, const char *contents) {
    FILE *file;
    if (!path || !*path || marker_file_exists(path)) return false;
    file=fopen(path,"w");
    if (!file) return false;
    if (contents) fputs(contents,file);
    fclose(file);
    return true;
}

/* Reads a running session's output while it waits, as a terminal does. One
 * that is not read fills up (after about 1 KiB on macOS), and a control centre
 * blocked on writing its frame never does what the file records. */
static bool wait_for_file(struct session *session, const char *path, long timeout_ms) {
    long long deadline=monotonic_ms()+timeout_ms;
    while (monotonic_ms()<deadline) {
        if (session) session_drain(session);
        if (marker_file_exists(path)) return true;
        sleep_ms(10);
    }
    return marker_file_exists(path);
}

static bool pids_gone(const char *path) {
    FILE *file;
    long pid;
    unsigned count=0U;
    int trailing;
    if (!path || (file=fopen(path,"r")) == NULL) return false;
    while (fscanf(file,"%ld",&pid) == 1) {
        if (pid <= 0 || pid > (long)INT_MAX || kill((pid_t)pid,0) == 0 || errno != ESRCH) {
            fclose(file); return false;
        }
        count++;
    }
    do trailing=fgetc(file); while (trailing==' ' || trailing=='\t' || trailing=='\n' || trailing=='\r');
    fclose(file);
    return count > 0U && trailing == EOF;
}

/* A terminated descendant stays in the process table as a zombie until its
 * parent reaps it; once orphaned it belongs to init, and some inits (such as a
 * container's) collect orphans on a schedule of a second or two rather than at
 * once. The TUI reaps only its own child, so "gone" is checked within a bound. */
#define PIDS_GONE_GRACE_MS 3000L
/* Raw mode comes first; the capture owner exists only after the first refresh
 * has located the repository (one git process), read the store and started the
 * CLI, and on a loaded or cold machine that takes well over a second. Waiting
 * returns the moment the owner has recorded itself, so the bound only decides
 * how long a TUI that never starts the capture is waited for, and it equals
 * the 12 s these cases already allow a state read. */
#define CAPTURE_OWNER_START_MS 12000L
static bool pids_gone_within(const char *path, long timeout_ms) {
    long long deadline=monotonic_ms()+timeout_ms;
    while (!pids_gone(path)) {
        if (monotonic_ms()>=deadline) return false;
        sleep_ms(10);
    }
    return true;
}

/* Copies the first `count` PIDs recorded: the fixture run that timed out
 * (owner, then descendant). A periodic refresh may already have started the
 * fixture again and appended a live pair before this copy is taken, so
 * copying everything recorded so far would wait on that newer run. */
static bool snapshot_pids(const char *path, unsigned count, char *copy, size_t capacity) {
    FILE *in, *out; long pid; unsigned copied=0U; bool ok;
    if (!path || (in=fopen(path,"r")) == NULL) return false;
    snprintf(copy, capacity, "%s.snapshot", path);
    if ((out=fopen(copy,"w")) == NULL) { fclose(in); return false; }
    while (copied < count && fscanf(in,"%ld",&pid) == 1) { fprintf(out,"%ld\n",pid); copied++; }
    ok=!ferror(in) && !ferror(out) && copied == count;
    fclose(in);
    return fclose(out) == 0 && ok;
}

static bool wait_for_stop_drain(struct session *session, const char *path, long timeout_ms,
                                char *captured, size_t *used, long long *stopped_at) {
    long long deadline=monotonic_ms()+timeout_ms;
    while (monotonic_ms()<deadline && !marker_file_exists(path)) {
        char buffer[4096]; ssize_t length=read_marker_output(session,buffer,sizeof(buffer));
        if (length>0) {
            size_t available=*used<65535U ? 65535U-*used : 0U;
            size_t copy=(size_t)length<available ? (size_t)length : available;
            if (copy>0U) { memcpy(captured+*used,buffer,copy); *used+=copy; captured[*used]='\0'; }
        } else sleep_ms(10);
    }
    *stopped_at=monotonic_ms();
    return marker_file_exists(path);
}

static void capture_bytes(char *captured, size_t *used, const char *buffer, size_t length) {
    const size_t capacity = 65535U;
    if (length >= capacity) {
        memcpy(captured, buffer + length - capacity, capacity);
        *used = capacity;
    } else {
        size_t drop = *used + length > capacity ? *used + length - capacity : 0U;
        if (drop > 0U) {
            memmove(captured, captured + drop, *used - drop);
            *used -= drop;
        }
        memcpy(captured + *used, buffer, length);
        *used += length;
    }
    captured[*used] = '\0';
}

static long long monotonic_ms(void) {
    struct timespec value;
    (void)clock_gettime(CLOCK_MONOTONIC, &value);
    return (long long)value.tv_sec * 1000LL + value.tv_nsec / 1000000LL;
}

static void write_input(int fd, const char *data, size_t length) {
    size_t written = 0U;
    long long deadline = monotonic_ms() + 1000LL;
    while (written < length) {
        ssize_t result = write(fd, data + written, length - written);
        if (result > 0) {
            written += (size_t)result;
        } else if (result < 0 && errno == EINTR) {
            continue;
        } else if (result < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            fd_set writefds;
            struct timeval timeout;
            long long remaining = deadline - monotonic_ms();
            int ready;
            if (remaining <= 0LL) break;
            FD_ZERO(&writefds);
            FD_SET(fd, &writefds);
            timeout.tv_sec = (time_t)(remaining / 1000LL);
            timeout.tv_usec = (suseconds_t)((remaining % 1000LL) * 1000LL);
            ready = select(fd + 1, NULL, &writefds, NULL, &timeout);
            if (ready > 0 || (ready < 0 && errno == EINTR)) continue;
            break;
        } else {
            break;
        }
    }
    if (written != length) {
        fprintf(stderr, "short pseudo-terminal input write: %zu of %zu bytes\n", written, length);
        exit(1);
    }
}

/* Discard pending output from the marker stream, but still feed it to the
 * emulator: the incremental presenter never re-sends a cell it already drew,
 * so a frame read here and not fed would leave the reconstructed screen
 * permanently behind the real one. */
static void drain_output(struct session *session) {
    session_drain(session);
}

static bool same_terminal(const struct termios *left, const struct termios *right) {
    return left->c_iflag == right->c_iflag && left->c_oflag == right->c_oflag &&
           left->c_cflag == right->c_cflag && left->c_lflag == right->c_lflag &&
           memcmp(left->c_cc, right->c_cc, sizeof(left->c_cc)) == 0;
}

/* The control centre reads its heads from Hydra's state store, never from a
 * rows file. A session of the fixture hydra therefore runs in the store of a
 * rows fixture (tests/fixtures/tui/rows-store.sh): HYDRA_TUI_FIXTURE's, or
 * native-v2.tsv's. A store is built once per rows file, by the process that
 * runs the cases, and removed when it ends; a case that forks uses the stores
 * built so far. main names the fixture directory; without one (the measuring
 * modes, which bring a repository and a store of their own) no store is made. */
static char fixture_dir[PATH_MAX], store_base[PATH_MAX];
static struct { char rows[PATH_MAX + 32], path[PATH_MAX + 32]; } stores[8];
static size_t store_count;
static pid_t store_owner;

static bool run_command(char *const argv[]) {
    pid_t pid = fork();
    int status = 0;
    if (pid == 0) { execvp(argv[0], argv); _exit(127); }
    while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR) { }
    return pid > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static void remove_stores(void) {
    char *argv[] = {"rm", "-rf", store_base, NULL};
    if (store_base[0] && getpid() == store_owner) (void)run_command(argv);
}

/* The rows file the store is built from: HYDRA_TUI_FIXTURE's, or native-v2.tsv's. */
static void fixture_rows(char rows[PATH_MAX + 32]) {
    const char *named = getenv("HYDRA_TUI_FIXTURE");
    if (named) snprintf(rows, PATH_MAX + 32, "%s", named);
    else snprintf(rows, PATH_MAX + 32, "%s/native-v2.tsv", fixture_dir);
}

/* The directory that holds every store, made on first use and removed at exit. */
static bool make_store_base(void) {
    const char *temp = getenv("TMPDIR");
    if (store_base[0]) return true;
    snprintf(store_base, sizeof(store_base), "%s/hydra-pty-store.XXXXXX", temp && temp[0] ? temp : "/tmp");
    if (!mkdtemp(store_base)) { store_base[0] = '\0'; return false; }
    (void)atexit(remove_stores);
    return true;
}

static const char *build_store(const char *rows) {
    char script[PATH_MAX + 32];
    char *argv[5];
    snprintf(script, sizeof(script), "%s/rows-store.sh", fixture_dir);
    snprintf(stores[store_count].rows, sizeof(stores[0].rows), "%s", rows);
    snprintf(stores[store_count].path, sizeof(stores[0].path), "%s/%zu", store_base, store_count);
    argv[0] = "sh"; argv[1] = script; argv[2] = (char *)rows; argv[3] = stores[store_count].path; argv[4] = NULL;
    if (!run_command(argv)) { fprintf(stderr, "cannot build the state store of %s\n", rows); return NULL; }
    return stores[store_count++].path;
}

static const char *fixture_store(void) {
    char rows[PATH_MAX + 32];
    size_t i;
    if (!fixture_dir[0] || getenv("HYDRA_FIXTURE_REPO") || getenv("HYDRA_TEST_PUBLIC_ENTRY")) return NULL;
    fixture_rows(rows);
    for (i = 0; i < store_count; i++) if (!strcmp(stores[i].rows, rows)) return stores[i].path;
    if (store_count == sizeof(stores) / sizeof(stores[0]) || getpid() != store_owner) return NULL;
    if (!make_store_base()) return NULL;
    return build_store(rows);
}

static void execute_test_tui(const char *tui_path, const char *hydra_path) {
    if (getenv("HYDRA_TEST_PUBLIC_ENTRY")) execl(hydra_path, hydra_path, (char *)NULL);
    else if (getenv("HYDRA_TEST_FLEET_ATTACH")) execl(tui_path, tui_path, "--hydra", hydra_path, "--fleet", "--view", "work", (char *)NULL);
    else if (getenv("HYDRA_TEST_FLEET_VIEW")) execl(tui_path, tui_path, "--hydra", hydra_path, "--fleet", "--view", "hosts", (char *)NULL);
    else if (getenv("HYDRA_TEST_OVERVIEW")) execl(tui_path, tui_path, "--hydra", hydra_path, "--view", "overview", (char *)NULL);
    else execl(tui_path, tui_path, "--hydra", hydra_path, "--view", "work", (char *)NULL);
}

/* The child's own session and controlling terminal, standard streams on the slave. */
static void child_terminal(const struct session *session) {
    close(session->master);
    if (setsid() < 0) _exit(120);
#ifdef TIOCSCTTY
    (void)ioctl(session->slave, TIOCSCTTY, 0);
#endif
    if (dup2(session->slave, STDIN_FILENO) < 0 || dup2(session->slave, STDOUT_FILENO) < 0 ||
        dup2(session->slave, STDERR_FILENO) < 0) _exit(121);
    if (session->slave > STDERR_FILENO) close(session->slave);
}

/* The working directory and HYDRA_HOME of a fixture store. */
static void child_enter_store(const char *store) {
    char place[PATH_MAX];
    snprintf(place, sizeof(place), "%s/repo", store);
    if (chdir(place) != 0) _exit(122);
    snprintf(place, sizeof(place), "%s/home", store);
    setenv("HYDRA_HOME", place, 1);
    setenv("HYDRA_TEST_STORE", store, 1);
}

static void child_environment(const char *fake_bin, const char *store) {
    char path[4096];
    const char *old_path = getenv("PATH");
    const char *fixture_repo;
    snprintf(path, sizeof(path), "%s:%s", fake_bin, old_path == NULL ? "" : old_path);
    setenv("TERM", "xterm-256color", 1);
    if (getenv("HYDRA_TEST_COLOR") != NULL) unsetenv("NO_COLOR");
    else setenv("NO_COLOR", "1", 1);
    setenv("PATH", path, 1);
    fixture_repo = getenv("HYDRA_FIXTURE_REPO");
    if (fixture_repo != NULL && chdir(fixture_repo) != 0) _exit(122);
    if (store != NULL) child_enter_store(store);
}

static void child_limits(void) {
    const char *stack_kb;
    /* As under nohup or as a background job of a shell without job control. */
    if (getenv("HYDRA_TEST_SIGNALS_IGNORED") != NULL) {
        (void)signal(SIGINT, SIG_IGN); (void)signal(SIGHUP, SIG_IGN);
    }
    /* As after `ulimit -s`: a stack limit in kilobytes. */
    stack_kb = getenv("HYDRA_TEST_STACK_KB");
    if (stack_kb != NULL) {
        struct rlimit stack;
        stack.rlim_cur = stack.rlim_max = (rlim_t)strtoul(stack_kb, NULL, 10) * 1024U;
        if (setrlimit(RLIMIT_STACK, &stack) != 0) _exit(123);
    }
}

static void child_session(const struct session *session, const char *tui, const char *hydra, const char *fake_bin,
                          const char *store) {
    char *tui_path = strdup(tui), *hydra_path = strdup(hydra);
    if (!tui_path || !hydra_path) _exit(119);
    child_terminal(session);
    child_environment(fake_bin, store);
    child_limits();
    execute_test_tui(tui_path, hydra_path);
    _exit(127);
}

struct i1_measurement {
    struct session session;
    char tag[128];
    char transcript[65536];
    size_t transcript_used;
    bool workspace_ready;
    bool attached;
    bool handshake;
};

static bool measure_i1_start(struct i1_measurement *measurement, const char *tui,
                             const char *hydra) {
    measurement->transcript[0] = '\0';
    if (open_session(&measurement->session, tui, hydra, "/usr/bin", 120, 40) != 0) return false;
    if (!wait_for_raw(&measurement->session)) {
        close_session(&measurement->session);
        return false;
    }
    /* Work, with its conversation pane, is the screen Hydra opens on. */
    measurement->workspace_ready = wait_for_marker_capture(&measurement->session, "Heads \xe2\x94\x80", 3000,
                                                            measurement->transcript, &measurement->transcript_used);
    if (!measurement->workspace_ready) return true;
    write_input(measurement->session.master, "a", 1U);
    measurement->attached = wait_for_marker_capture(&measurement->session,
        "typing to ", 5000, measurement->transcript,
        &measurement->transcript_used);
    if (measurement->attached && getenv("HYDRA_I1_READY_FILE") != NULL) {
        char ready[128];
        (void)snprintf(ready, sizeof(ready), "observer_pid=%ld\ntui_pid=%ld\n",
                       (long)getpid(), (long)measurement->session.pid);
        measurement->handshake = write_marker_file(getenv("HYDRA_I1_READY_FILE"), ready) &&
            wait_for_file(NULL, getenv("HYDRA_I1_GO_FILE"), 30000);
    }
    return true;
}

static void measure_i1_command(struct i1_measurement *measurement, const char *seed) {
    char command[256];
    if (!measurement->attached || (getenv("HYDRA_I1_READY_FILE") && !measurement->handshake)) return;
    (void)snprintf(command, sizeof(command), "printf 'I1-INPUT-'; printf '%s'; printf 'TAG'; printf '\\n'; sleep 1\n", seed);
    write_input(measurement->session.master, command, strlen(command));
}

static bool measure_i1_response(struct i1_measurement *measurement, const char *seed) {
    char expected[160];
    if (!measurement->attached || (getenv("HYDRA_I1_READY_FILE") && !measurement->handshake)) return false;
    (void)snprintf(expected, sizeof(expected), "I1-INPUT-%sTAG", seed);
    return wait_for_marker_capture(&measurement->session, expected, 3000,
                                   measurement->transcript, &measurement->transcript_used);
}

static void measure_i1_artifact(const struct i1_measurement *measurement, bool complete,
                                int exit_status, bool restored) {
    const char *artifact_dir = getenv("HYDRA_I1_ARTIFACT_DIR");
    char path[4096];
    FILE *file;
    if (!artifact_dir || !*artifact_dir) artifact_dir = "/tmp";
    if (complete && measurement->workspace_ready && measurement->attached && exit_status == 0 && restored) return;
    if (snprintf(path, sizeof(path), "%s/i1-pty-%ld.raw", artifact_dir, (long)getpid()) >= (int)sizeof(path)) return;
    file = fopen(path, "w");
    if (file) { (void)fwrite(measurement->transcript, 1, measurement->transcript_used, file); fclose(file); }
}

static int measure_i1_prepare(struct i1_measurement *measurement, char *hydra,
                              size_t hydra_size, char *cwd, size_t cwd_size,
                              const char *seed) {
    const char *root = getenv("HYDRA_SOURCE_ROOT");
    if (!root || !getenv("HYDRA_FIXTURE_REPO") || !getenv("HYDRA_HOME") || !seed || !*seed ||
        snprintf(hydra, hydra_size, "%s/bin/hydra", root) >= (int)hydra_size) return 2;
    if (snprintf(measurement->tag, sizeof(measurement->tag), "I1-INPUT-%s", seed) >= (int)sizeof(measurement->tag)) return 2;
    if (!getcwd(cwd, cwd_size) || chdir(getenv("HYDRA_FIXTURE_REPO")) ||
        setenv("HYDRA_NO_SWITCH", "1", 1) || setenv("HYDRA_NONINTERACTIVE", "1", 1) || chdir(cwd)) return 1;
    return 0;
}

static int measure_i1(const char *tui, unsigned heads, const char *seed) {
    struct i1_measurement measurement = {0};
    struct rusage before, after;
    long long sent, observed;
    char cwd[4096];
    bool complete = false, restored = false, stop_received = false;
    int exit_status = 254;
    char hydra[4096];
    int preparation = measure_i1_prepare(&measurement, hydra, sizeof(hydra), cwd, sizeof(cwd), seed);
    if (preparation != 0) return preparation;
    (void)getrusage(RUSAGE_SELF, &before);
    if (!measure_i1_start(&measurement, tui, hydra)) return 1;
    sent=monotonic_ms();
    measure_i1_command(&measurement, seed);
    complete = measure_i1_response(&measurement, seed);
    observed=monotonic_ms();
    long long interval_stop=observed;
    if (measurement.handshake) stop_received=wait_for_stop_drain(&measurement.session,getenv("HYDRA_I1_STOP_FILE"),6000,
                                                     measurement.transcript,&measurement.transcript_used,&interval_stop);
    /* Ctrl-\ q is Hydra's documented quit chord and exits the observer
     * while closing its attachment clients. */
    write_input(measurement.session.master,"\034q",2U);
    exit_status=wait_for_exit(&measurement.session);
    restored=terminal_restored(&measurement.session);
    close_session(&measurement.session);
    (void)getrusage(RUSAGE_SELF, &after);
    measure_i1_artifact(&measurement, complete, exit_status, restored);
    printf("{\"schema_version\":1,\"benchmark\":\"native-tui-i1-attached-pty\",\"heads\":%u,\"clients\":1,\"view\":\"workspace-attached-pane\",\"tag\":\"%s\",\"observer_pid\":%ld,\"tui_pid\":%ld,\"measurement_start_ts_ms\":%lld,\"measurement_stop_ts_ms\":%lld,\"stop_received\":%s,\"outer_pty_bytes\":%zu,\"input_sent_ts_ms\":%lld,\"frame_observed_ts_ms\":%lld,\"frame_latency_ms\":%lld,\"pty_frame_completion\":%s,\"workspace_ready\":%s,\"attached\":%s,\"exit_status\":%d,\"terminal_restored\":%s,\"observer_cpu_ms\":%ld,\"tui_subtree_cpu_ms\":null}\n",
           heads,measurement.tag,(long)getpid(),(long)measurement.session.pid,sent,interval_stop,stop_received ? "true" : "false",measurement.transcript_used,sent,observed,observed-sent,complete ? "true" : "false",
           measurement.workspace_ready ? "true" : "false", measurement.attached ? "true" : "false", exit_status,
           restored ? "true" : "false",
           (long)(((after.ru_utime.tv_sec-before.ru_utime.tv_sec)*1000L +
                   (after.ru_utime.tv_usec-before.ru_utime.tv_usec)/1000L +
                   (after.ru_stime.tv_sec-before.ru_stime.tv_sec)*1000L +
                   (after.ru_stime.tv_usec-before.ru_stime.tv_usec)/1000L)));
    return complete && measurement.workspace_ready && measurement.attached && exit_status==0 && restored &&
        (!getenv("HYDRA_I1_READY_FILE") || stop_received) ? 0 : 1;
}

static int open_session(struct session *session, const char *tui, const char *hydra,
                        const char *fake_bin, unsigned short cols, unsigned short rows) {
    char *slave_name;
    struct winsize size;
    pid_t pid;
    const char *store = fixture_store();
    *session = (struct session){.pid = -1, .master = -1, .slave = -1};
    if (!tui || !hydra || !fake_bin) return -1;
    session->master = posix_openpt(O_RDWR | O_NOCTTY);
    if (session->master < 0 || grantpt(session->master) != 0 || unlockpt(session->master) != 0) goto failed;
    slave_name = ptsname(session->master);
    if (slave_name == NULL) goto failed;
    session->slave = open(slave_name, O_RDWR | O_NOCTTY);
    if (session->slave < 0 || tcgetattr(session->slave, &session->original) != 0) goto failed;
    memset(&size, 0, sizeof(size));
    size.ws_col = cols; size.ws_row = rows;
    if (ioctl(session->master, TIOCSWINSZ, &size) != 0) goto failed;
    pid = fork();
    if (pid < 0) goto failed;
    if (pid == 0) child_session(session, tui, hydra, fake_bin, store);
    session->pid = pid;
    (void)fcntl(session->master, F_SETFL, fcntl(session->master, F_GETFL) | O_NONBLOCK);
    return 0;
failed:
    if (session->slave >= 0) close(session->slave);
    if (session->master >= 0) close(session->master);
    session->slave = session->master = -1;
    return -1;
}

static bool wait_for_raw(struct session *session) {
    int attempt;
    /* Real repositories with a ten-head inventory can take a few seconds for
     * the first hydra data refresh; do not confuse that with a failed PTY. */
    for (attempt = 0; attempt < 300; attempt++) {
        struct termios current;
        int status;
        drain_start_output(session);
        if (waitpid(session->pid, &status, WNOHANG) == session->pid) {
            if (getenv("HYDRA_I1_ARTIFACT_DIR") != NULL)
                fprintf(stderr, "i1: TUI exited before raw mode (status=%d)\n", status);
            return false;
        }
        if (tcgetattr(session->slave, &current) == 0 &&
            (current.c_lflag & (ICANON | ECHO)) == 0) return true;
        sleep_ms(20);
    }
    return false;
}

/* Raw mode is the startup responsiveness barrier; model-dependent tests use
 * this separate barrier so delayed observations remain genuinely asynchronous. */
static bool wait_for_model(struct session *session) {
    /* Work's list ends with its counts ("3 heads · 3 need you", "1 head")
     * once the first snapshot is drawn. */
    long long deadline = monotonic_ms() + 12000;
    while (monotonic_ms() < deadline) {
        if (wait_for_marker(session, " heads \xc2\xb7", 100) || wait_for_marker(session, " head \xc2\xb7", 1) ||
            wait_for_marker(session, "1 head ", 1) || wait_for_marker(session, " heads ", 1)) return true;
    }
    return false;
}

static void drain_start_output(struct session *session) {
    char buffer[4096];
    ssize_t length;
    if (getenv("HYDRA_I1_ARTIFACT_DIR") == NULL) { session_drain(session); return; }
    do {
        length = read(session->master, buffer, sizeof(buffer));
        if (length > 0) {
            char path[4096];
            FILE *file;
            session_feed(session, buffer, (size_t)length);
            if (snprintf(path, sizeof(path), "%s/i1-pty-start.raw", getenv("HYDRA_I1_ARTIFACT_DIR")) < (int)sizeof(path) &&
                (file = fopen(path, "a")) != NULL) {
                (void)fwrite(buffer, 1, (size_t)length, file);
                fclose(file);
            }
        }
    } while (length > 0);
}

static ssize_t read_marker_output(struct session *session, char *buffer, size_t size) {
    ssize_t length;
    if (session->slow_output && size > 64U) size = 64U;
    length = read(session->master, buffer, size);
    if (length > 0) session_feed(session, buffer, (size_t)length);
    if (session->slow_output && length > 0) sleep_ms(2);
    return length;
}

/* Keep both observations: one PTY read can contain the entire frame. */
/* Update both marker flags from the captured stream and the reconstructed
 * screen; returns true once every requested marker has been seen. */
static bool markers_seen(struct session *session, const char *captured, const char *marker,
                         const char *second, bool *found, bool *found_second) {
    *found = *found || (captured && strstr(captured, marker) != NULL) || session_visible(session, marker);
    if (second != NULL)
        *found_second = *found_second || (captured && strstr(captured, second) != NULL) || session_visible(session, second);
    return *found && *found_second;
}

static void compact_capture(char *captured, size_t *used, size_t size) {
    if (*used <= size / 2U) return;
    memmove(captured, captured + *used / 2U, *used - *used / 2U);
    *used -= *used / 2U;
    captured[*used] = '\0';
}

static bool wait_for_markers(struct session *session, const char *marker,
                             const char *second, long timeout_ms) {
    bool found = false, found_second = second == NULL;
    char captured[16384] = "";
    size_t used = 0U;
    long long deadline = monotonic_ms() + timeout_ms;
    while (monotonic_ms() < deadline) {
        ssize_t length = read_marker_output(session, captured + used, sizeof(captured) - used - 1U);
        if (length > 0) {
            used += (size_t)length;
            captured[used] = '\0';
            if (markers_seen(session, captured, marker, second, &found, &found_second)) return true;
            compact_capture(captured, &used, sizeof(captured));
        } else {
            /* Idle: the incremental presenter emits nothing for content already
             * on screen, so consult the reconstructed screen before sleeping. */
            if (markers_seen(session, NULL, marker, second, &found, &found_second)) return true;
            sleep_ms(10);
        }
    }
    return false;
}

static bool wait_for_marker(struct session *session, const char *marker, long timeout_ms) {
    return wait_for_markers(session, marker, NULL, timeout_ms);
}

static bool wait_for_marker_capture(struct session *session, const char *marker, long timeout_ms,
                                    char *captured, size_t *used) {
    long long deadline = monotonic_ms() + timeout_ms;
    while (monotonic_ms() < deadline) {
        char buffer[4096];
        ssize_t length = read_marker_output(session, buffer, sizeof(buffer));
        if (length > 0) {
            if ((size_t)length > sizeof(buffer)) return false;
            capture_bytes(captured, used, buffer, (size_t)length);
            if (strstr(captured, marker) != NULL || session_visible(session, marker)) return true;
        } else {
            if (session_visible(session, marker)) return true;
            sleep_ms(10);
        }
    }
    return false;
}

static bool still_running(struct session *session) {
    int status;
    session_drain(session);
    return waitpid(session->pid, &status, WNOHANG) == 0;
}

static int wait_for_exit(struct session *session) {
    int attempt, status = 0;
    for (attempt = 0; attempt < 150; attempt++) {
        pid_t waited;
        drain_output(session);
        waited = waitpid(session->pid, &status, WNOHANG);
        if (waited == session->pid) {
            if (WIFEXITED(status)) return WEXITSTATUS(status);
            if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
            return 255;
        }
        sleep_ms(20);
    }
    kill(session->pid, SIGKILL);
    (void)waitpid(session->pid, &status, 0);
    return 254;
}

/* Like wait_for_exit with a bound of its own: 254 when the session had to be
 * killed because it was still running after timeout_ms. */
static int wait_for_exit_within(struct session *session, long timeout_ms) {
    long long deadline = monotonic_ms() + timeout_ms;
    int status = 0;
    for (;;) {
        drain_output(session);
        if (waitpid(session->pid, &status, WNOHANG) == session->pid) break;
        if (monotonic_ms() >= deadline) {
            kill(session->pid, SIGKILL);
            (void)waitpid(session->pid, &status, 0);
            return 254;
        }
        sleep_ms(20);
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 255;
}

static bool terminal_restored(struct session *session) {
    struct termios current;
    if (tcgetattr(session->slave, &current) != 0 && tcgetattr(session->master, &current) != 0) {
        printf("  tcgetattr failed: %s\n", strerror(errno));
        return false;
    }
    if (!same_terminal(&session->original, &current)) {
        printf("  terminal before iflag=%lu oflag=%lu cflag=%lu lflag=%lu VMIN=%u VTIME=%u\n",
               (unsigned long)session->original.c_iflag, (unsigned long)session->original.c_oflag,
               (unsigned long)session->original.c_cflag, (unsigned long)session->original.c_lflag,
               session->original.c_cc[VMIN], session->original.c_cc[VTIME]);
        printf("  terminal after  iflag=%lu oflag=%lu cflag=%lu lflag=%lu VMIN=%u VTIME=%u\n",
               (unsigned long)current.c_iflag, (unsigned long)current.c_oflag,
               (unsigned long)current.c_cflag, (unsigned long)current.c_lflag,
               current.c_cc[VMIN], current.c_cc[VTIME]);
        return false;
    }
    return true;
}

static void close_session(struct session *session) {
    close(session->master);
    close(session->slave);
    free(session->screen);
    session->screen = NULL;
}

#include "test_tui_mouse.inc"
#include "test_tui_themes.inc"
#include "test_tui_palette.inc"

static void test_session_failure(void) {
    pid_t pid = fork();
    int status = 0;
    if (pid == 0) {
        struct rlimit limit = {0, 0};
        struct session session;
        if (setrlimit(RLIMIT_NOFILE, &limit) != 0) _exit(2);
        int opened = open_session(&session, "/usr/bin/false", "/usr/bin/false", "", 80, 24);
        _exit(opened == -1 && session.pid == -1 && session.master == -1 && session.slave == -1 ? 0 : 1);
    }
    result(pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0,
           "failed PTY setup leaves no live session handles");
    pid = fork();
    if (pid == 0) {
        struct session session;
        if (setenv("HYDRA_FIXTURE_REPO", "/dev/null", 1) != 0 ||
            open_session(&session, "/bin/sh", "/usr/bin/false", "", 80, 24) != 0) _exit(2);
        bool stopped = wait_for_exit(&session) == 122 && terminal_restored(&session);
        close_session(&session);
        _exit(stopped ? 0 : 1);
    }
    result(pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0,
           "invalid fixture directory fails before launch and preserves the terminal");
}

/* The whole of a small file equals text. */
static bool file_has(const char *path, const char *text) {
    char buffer[4096];
    size_t length;
    FILE *file = fopen(path, "r");
    if (!file) return false;
    length = fread(buffer, 1U, sizeof(buffer) - 1U, file);
    buffer[length] = '\0';
    fclose(file);
    return !strcmp(buffer, text);
}

/* The model is several megabytes and is not kept on the stack: the control
 * centre starts, shows its heads and quits under a stack limit far below the
 * usual 8 MB. */
static void test_small_stack(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    bool opened;
    (void)setenv("HYDRA_TEST_STACK_KB", "1024", 1);
    opened = result(open_session(&session, tui, hydra, fake_bin, 80, 24) == 0, "open terminal with a 1 MB stack limit");
    (void)unsetenv("HYDRA_TEST_STACK_KB");
    if (!opened) return;
    result(wait_for_raw(&session) && wait_for_model(&session), "the control centre starts and shows its heads with a 1 MB stack limit");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "small stack session exits with terminal restoration");
    close_session(&session);
}

static void test_small_list(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    if (!result(open_session(&session, tui, hydra, fake_bin, 40, 10) == 0, "open minimum-size terminal")) return;
    result(wait_for_raw(&session), "small list enters raw mode");
    (void)wait_for_model(&session);
    write_input(session.master, "/", 1U);
    (void)wait_for_marker(&session, "Filter heads", 1000);
    write_input(session.master, "feature\n", 8U);
    (void)wait_for_marker(&session, "Filter: feature", 1000);
    write_input(session.master, "jj", 2U);
    result(wait_for_selected(&session, "feature-unavail", 1000), "selection scrolls into view in a short filtered list");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "small list exits with exact terminal restoration");
    close_session(&session);
}

static void test_interaction(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    struct winsize size;
    const char paste[] = "\033[200~pasted-q-:kill\033[201~";
    char large_paste[8300];
    size_t paste_offset;
    const char mouse[] = "\033[<0;12;4M";
    char spawn_path[128], group_path[128], spawned[16384] = "";
    FILE *spawn_file;
    snprintf(spawn_path, sizeof(spawn_path), "/tmp/hydra-pty-spawn-argv-%ld", (long)getpid());
    snprintf(group_path, sizeof(group_path), "/tmp/hydra-pty-group-argv-%ld", (long)getpid());
    (void)unlink(spawn_path);
    (void)unlink(group_path);
    (void)setenv("HYDRA_TEST_GROUP_ARGV", group_path, 1);
    (void)setenv("TMUX", "test", 1);
    (void)setenv("FAKE_TMUX_CURRENT_SESSION", "hydra-feature-live", 1);
    (void)setenv("HYDRA_TEST_SPAWN_ARGV", spawn_path, 1);
    bool opened = result(open_session(&session, tui, hydra, fake_bin, 80, 24) == 0, "open real pseudo-terminal");
    (void)unsetenv("TMUX");
    (void)unsetenv("FAKE_TMUX_CURRENT_SESSION");
    (void)unsetenv("HYDRA_TEST_SPAWN_ARGV");
    (void)unsetenv("HYDRA_TEST_GROUP_ARGV");
    if (!opened) return;
    result(wait_for_raw(&session), "interactive TUI enters raw mode");
    (void)wait_for_model(&session);
    /* ] shows the next page of the shared pane: the selected head's Details. */
    write_input(session.master, "j]", 2U);
    result(wait_for_marker(&session, "Session     terminal gone", 1000),
           "keyboard navigation shows the selected head's details");
    write_input(session.master, "\033[A]", 4U);
    result(wait_for_marker(&session, "Session     running", 1000),
           "arrow-key navigation remains bounded and deterministic");
    write_input(session.master, "d", 1U);
    result(wait_for_marker(&session, "liveness: live", 1000), "diagnostics are reachable on demand");
    write_input(session.master, "\033", 1U);
    result(wait_for_marker(&session, "Session     running", 1000), "Escape leaves the technical details");
    write_input(session.master, "/", 1U);
    result(wait_for_marker(&session, "Filter heads", 1000), "keyboard filter prompt is reachable");
    write_input(session.master, "FEATURE-STALE\n", 14U);
    result(wait_for_marker(&session, "Filter: FEATURE-STALE", 1000),
           "keyboard-only filter is case-insensitive and returns to raw mode");
    write_input(session.master, "k]", 2U);
    result(wait_for_marker(&session, "Session     terminal gone", 1000),
           "filtered navigation and details stay on the visible head");
    write_input(session.master, "/", 1U);
    (void)wait_for_marker(&session, "Filter heads", 1000);
    write_input(session.master, "does-not-exist\n", 15U);
    (void)wait_for_marker(&session, "No heads match", 1000);
    write_input(session.master, "\r", 1U);
    result(wait_for_marker(&session, "Select a head first", 1000),
           "head actions are disabled when the filter has no match");
    write_input(session.master, "/", 1U);
    (void)wait_for_marker(&session, "Filter heads", 1000);
    write_input(session.master, "\n", 1U);
    result(wait_for_marker(&session, "\xe2\x97\x86 hydra", 1000),
           "keyboard-only filter can be cleared");
    write_input(session.master, paste, sizeof(paste) - 1U);
    sleep_ms(150);
    result(still_running(&session), "bracketed paste cannot inject quit or actions");
    memset(large_paste, '9', sizeof(large_paste));
    memcpy(large_paste, "\033[200~", 6U);
    memcpy(large_paste + sizeof(large_paste) - 7U, "q\033[201~", 7U);
    for (paste_offset = 0U; paste_offset < sizeof(large_paste); paste_offset += 100U) {
        write_input(session.master, large_paste + paste_offset, 100U);
        sleep_ms(2);
        drain_output(&session);
    }
    write_input(session.master, "?", 1U);
    result(wait_for_marker(&session, "KEYBOARD HELP", 2000), "oversized paste cannot inject quit and preserves the next key");
    write_input(session.master, "?", 1U);
    result(wait_for_marker(&session, "\xe2\x97\x86 hydra", 1000), "keyboard input resumes after oversized paste");
    write_input(session.master, mouse, sizeof(mouse) - 1U);
    sleep_ms(100);
    result(still_running(&session), "mouse over a non-list view is inert");
    write_input(session.master, "p", 1U);
    sleep_ms(150);
    result(still_running(&session), "untrusted pane output cannot enter the input parser");
    write_input(session.master, "?", 1U);
    result(wait_for_marker(&session, "KEYBOARD HELP", 1000), "keyboard help is available in-product");
    write_input(session.master, "?", 1U);
    result(wait_for_marker(&session, "\xe2\x97\x86 hydra", 1000), "keyboard help closes in raw mode");
    write_input(session.master, ":", 1U);
    result(wait_for_marker(&session, "Commands", 1000), "dashboard action search is reachable");
    write_input(session.master, "dashboard\n", 10U);
    result(wait_for_marker(&session, "FAKE DASHBOARD", 1000), "dashboard delegates to the shell CLI");
    write_input(session.master, "\n", 1U);
    result(wait_for_marker(&session, "\xe2\x97\x86 hydra", 1000), "dashboard returns to native raw mode");
    write_input(session.master, ":", 1U);
    (void)wait_for_marker(&session, "Commands", 1000);
    write_input(session.master, "spawn\n", 6U);
    (void)wait_for_marker(&session, "New task", 1000);
    write_input(session.master, "Feature Native", 14U);
    result(wait_for_marker(&session, "Branch: feature-native", 1000), "a task name with spaces shows its derived branch");
    /* One form: Tab to the agent, the next option (codex), Tab to the objective, Enter starts. */
    write_input(session.master, "\t\033[C\t", 5U);
    (void)wait_for_marker(&session, "Objective", 1000);
    result(session_visible(&session, "codex") && !session_visible(&session, "unavailable-agent"),
           "the new task form's Agent choice lists only the agents the CLI reports available");
    write_input(session.master, "\n", 1U);
    result(wait_for_marker(&session, "Task \"Feature Native\" started on branch feature-native", 2000),
           "new task launches through captured CLI without a return acknowledgement");
    spawn_file = fopen(spawn_path, "r");
    if (spawn_file != NULL) {
        size_t length = fread(spawned, 1U, sizeof(spawned) - 1U, spawn_file);
        spawned[length] = '\0';
        fclose(spawn_file);
    }
    (void)unlink(spawn_path);
    result(strstr(spawned, "spawn\nfeature-native\n--profile\ncodex\n--prompt\nTask: Feature Native\nBranch: feature-native\n") != NULL,
           "spawn receives the derived branch while the prompt keeps the task name");
    result(strstr(spawned, "tools sh, git, make and profile:codex;") != NULL &&
           strstr(spawned, "never tell the user to start Hydra from a .hydra-worktrees directory") != NULL,
           "planning handoff matches the guided local policy");
    result(strstr(spawned, "hydra plan schema") != NULL && strstr(spawned, "hydra plan propose <plan.json>") != NULL &&
           strstr(spawned, "never approve or run a plan yourself") != NULL && strstr(spawned, "--asset") == NULL,
           "planning handoff teaches the short plan form, not the expert schema");
    /* "Just do it" (the last field, one option right) gives the agent the
     * objective itself instead of the planning handoff. */
    write_input(session.master, ":", 1U);
    (void)wait_for_marker(&session, "Commands", 1000);
    write_input(session.master, "spawn\n", 6U);
    (void)wait_for_marker(&session, "New task", 1000);
    write_input(session.master, "Direct Task\t\tfix the totals\t\033[C", 31U);
    result(wait_for_marker(&session, "Just do it", 1000), "the new task form offers Plan first or Just do it");
    write_input(session.master, "\n", 1U);
    (void)wait_for_marker(&session, "started on branch direct-task", 2000);
    spawned[0] = '\0';
    spawn_file = fopen(spawn_path, "r");
    if (spawn_file != NULL) {
        size_t length = fread(spawned, 1U, sizeof(spawned) - 1U, spawn_file);
        spawned[length] = '\0';
        fclose(spawn_file);
    }
    (void)unlink(spawn_path);
    result(strstr(spawned, "--prompt\nTask: Direct Task\nBranch: direct-task\nObjective: fix the totals\n") != NULL &&
           strstr(spawned, "planning handoff") == NULL && strstr(spawned, "Never change the user's checkout") != NULL,
           "Just do it hands the agent the objective, kept to its worktree");
    write_input(session.master, "A", 1U);
    result(wait_for_marker(&session, "3 marked", 1000), "select-all marks every visible head");
    write_input(session.master, "G", 1U);
    (void)wait_for_marker(&session, "Group marked heads", 1000);
    write_input(session.master, "release\n", 8U);
    result(wait_for_marker(&session, "Grouped the marked heads", 2000) && file_has(group_path,
           "group\ncreate\nrelease\nfeature-live\nfeature-stale\nfeature-unavailable\n"),
           "bulk group assignment delegates explicit selected branches to the shell CLI, captured");
    (void)unlink(group_path);
    write_input(session.master, "A", 1U);
    (void)wait_for_marker(&session, "3 marked", 1000);
    write_input(session.master, "x", 1U);
    result(wait_for_markers(&session, "Remove 3 heads", "feature-unavailable)?", 1000),
           "bulk removal confirms the exact targets inside the UI");
    write_input(session.master, "y", 1U);
    result(wait_for_marker(&session, "Removed 2 heads; skipped the current session", 3000),
           "bulk removal delegates non-current branches, preserves the current session and reports in place");
    /* Still in raw mode and taking keys: help opens and closes. */
    write_input(session.master, "?", 1U);
    result(wait_for_marker(&session, "KEYBOARD HELP", 1000) && still_running(&session),
           "bulk kill returns to native raw mode");
    write_input(session.master, "\033", 1U);
    sleep_ms(60);
    memset(&size, 0, sizeof(size));
    size.ws_col = 41; size.ws_row = 10;
    (void)ioctl(session.master, TIOCSWINSZ, &size);
    size.ws_col = 120; size.ws_row = 40;
    (void)ioctl(session.master, TIOCSWINSZ, &size);
    sleep_ms(100);
    result(still_running(&session), "resize race remains interactive at the minimum layout");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0, "normal exit succeeds");
    result(terminal_restored(&session), "normal exit restores exact terminal state");
    close_session(&session);
}

static void test_fleet_attach(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char argv_path[128], captured[512] = "";
    FILE *argv_file;
    size_t length;
    snprintf(argv_path, sizeof(argv_path), "/tmp/hydra-i1-fleet-attach-%ld", (long)getpid());
    (void)unlink(argv_path);
    (void)setenv("HYDRA_TEST_FLEET_ATTACH", "1", 1);
    (void)setenv("HYDRA_TEST_FLEET_FRESH", "1", 1);
    (void)setenv("HYDRA_TEST_ATTACH_ARGV", argv_path, 1);
    if (!result(open_session(&session, tui, hydra, fake_bin, 80, 24) == 0,
                "open fleet attachment terminal")) {
        (void)unsetenv("HYDRA_TEST_FLEET_ATTACH");
        (void)unsetenv("HYDRA_TEST_FLEET_FRESH");
        (void)unsetenv("HYDRA_TEST_ATTACH_ARGV");
        return;
    }
    result(wait_for_raw(&session), "fleet view enters raw mode");
    (void)wait_for_model(&session);
    write_input(session.master, "a", 1U);
    sleep_ms(200);
    argv_file = fopen(argv_path, "r");
    if (argv_file != NULL) {
        length = fread(captured, 1U, sizeof(captured) - 1U, argv_file);
        captured[length] = '\0';
        fclose(argv_file);
    }
    result(strstr(captured, "fleet\nattach\nbuilder\n--project\n/work/project\n--instance\ninstance_aaaaaaaaaaaaaaaaaaaa\n--\nfeature-build\n") != NULL,
           "fleet attach uses exact host, project, and instance argv");
    result(wait_for_screen_text(&session, "FAKE REMOTE ATTACH", 80, 24, 2000), "fleet attachment renders its terminal in the initialized workspace");
    write_input(session.master, "\034q", 2U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "fleet attachment exits normally and restores terminal state");
    close_session(&session);
    (void)unlink(argv_path);
    (void)unsetenv("HYDRA_TEST_FLEET_FRESH");

    (void)unlink(argv_path);
    if (!result(open_session(&session, tui, hydra, fake_bin, 80, 24) == 0,
                "open unknown-freshness fleet attachment terminal")) {
        (void)unsetenv("HYDRA_TEST_FLEET_ATTACH");
        (void)unsetenv("HYDRA_TEST_ATTACH_ARGV");
        return;
    }
    result(wait_for_raw(&session), "unknown-freshness fleet view enters raw mode");
    (void)wait_for_model(&session);
    result(wait_for_marker(&session, "builder", 1000), "unknown-freshness fleet row is visible");
    write_input(session.master, "a", 1U);
    result(wait_for_marker(&session, "Remote target is stale", 3000), "unknown host freshness shows refusal notice");
    result(still_running(&session), "unknown host freshness refuses a new attachment");
    result(access(argv_path, F_OK) != 0, "unknown host freshness does not invoke remote attach");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0, "unknown-freshness fleet view exits cleanly");
    close_session(&session);
    (void)unsetenv("HYDRA_TEST_FLEET_ATTACH");
    (void)unsetenv("HYDRA_TEST_ATTACH_ARGV");
}

static void test_signal(const char *tui, const char *hydra, const char *fake_bin,
                        int signal_number, const char *name) {
    struct session session;
    char message[128];
    if (open_session(&session, tui, hydra, fake_bin, 80, 24) != 0) {
        result(false, name); return;
    }
    snprintf(message, sizeof(message), "%s reaches interactive raw mode", name);
    result(wait_for_raw(&session), message);
    (void)kill(session.pid, signal_number);
    result(wait_for_marker(&session, "\033[?1002l\033[?1006l", 1000), "signal disables mouse reporting");
    snprintf(message, sizeof(message), "%s exits with the signal category", name);
    result(wait_for_exit(&session) == 128 + signal_number, message);
    snprintf(message, sizeof(message), "%s restores exact terminal state", name);
    result(terminal_restored(&session), message);
    close_session(&session);
}

/* Started with its ending signals ignored, the control centre still ends on
 * them, restored, with the signal's status. */
static void test_signal_ignored_at_start(const char *tui, const char *hydra, const char *fake_bin) {
    (void)setenv("HYDRA_TEST_SIGNALS_IGNORED", "1", 1);
    test_signal(tui, hydra, fake_bin, SIGINT, "SIGINT ignored at start");
    test_signal(tui, hydra, fake_bin, SIGHUP, "SIGHUP ignored at start");
    (void)unsetenv("HYDRA_TEST_SIGNALS_IGNORED");
}

static void test_preflight_failure(const char *tui, const char *hydra, const char *fake_bin,
                                   unsigned short cols, unsigned short rows, int expected,
                                   bool await_failure, const char *failure_marker,
                                   const char *pid_file, bool quit_while_running,
                                   const char *message) {
    struct session session;
    if (open_session(&session, tui, hydra, fake_bin, cols, rows) != 0) {
        result(false, message); return;
    }
    if (expected == 0) {
        result(wait_for_raw(&session), message);
        if (quit_while_running) {
            result(wait_for_file(&session, pid_file, CAPTURE_OWNER_START_MS), "early quit observes a live capture owner");
            write_input(session.master, "q", 1U);
            result(wait_for_exit(&session) == 0, "early quit stops the active capture");
            result(pids_gone_within(pid_file, PIDS_GONE_GRACE_MS), "early quit removes the capture owner and descendant");
            result(terminal_restored(&session), "early quit preserves terminal state");
            close_session(&session);
            return;
        }
        if (await_failure)
            result(wait_for_marker(&session, failure_marker, 12000),
                   "failed observation reaches a bounded failure state");
        if (pid_file) {
            char recorded[200];
            /* Only the owner that timed out, and its descendant, must be gone here. */
            result(wait_for_file(&session, pid_file, 1000) && snapshot_pids(pid_file, 2U, recorded, sizeof(recorded)) &&
                   pids_gone_within(recorded, PIDS_GONE_GRACE_MS),
                   "timed-out capture owner and descendant are gone before quit");
            (void)unlink(recorded);
        }
        write_input(session.master, "q", 1U);
        result(wait_for_exit(&session) == 0, await_failure ?
               "bounded failed observation is reaped before quit" :
               "bounded failed observation quits cleanly");
        if (pid_file) result(pids_gone_within(pid_file, PIDS_GONE_GRACE_MS), "timed-out capture has no owner after quit");
    } else result(wait_for_exit(&session) == expected, message);
    result(terminal_restored(&session), "preflight failure preserves terminal state");
    close_session(&session);
}

/* The heads are the state store's: a CLI that fails every command leaves
 * them on screen, current, and the control centre quits cleanly. */
static void test_failing_cli(const char *tui, const char *fake_bin) {
    struct session session;
    if (!result(open_session(&session, tui, "/usr/bin/false", fake_bin, 80, 24) == 0, "open a terminal whose CLI fails every command")) return;
    result(wait_for_raw(&session) && wait_for_model(&session), "a CLI that fails every command still shows the store's heads");
    result(session_visible(&session, "live   feature-live") && !session_visible(&session, "showing last good snapshot"),
           "the head snapshot is current without the CLI");
    write_input(session.master, "q", 1U);
    result(wait_for_exit(&session) == 0 && terminal_restored(&session), "a failing CLI quits cleanly with the terminal restored");
    close_session(&session);
}

/* `--pipe-holder FILE`, started by holder-hydra.sh: a descendant of a
 * capture's producer that leaves the producer's session and keeps its output
 * open. It records its PID and lives for HOLDER_LIFE_MS at most, so nothing
 * is left behind on any path and a quit that waits for it fails the case
 * instead of hanging it. */
#define HOLDER_LIFE_MS 20000L
#define HOLDER_QUIT_BOUND_MS 10000L
static int pipe_holder(const char *path) {
    pid_t child = fork();
    FILE *file;
    if (child) return child < 0 ? 2 : 0;
    if (setsid() < 0 || !(file = fopen(path, "w"))) _exit(2);
    fprintf(file, "%ld\n", (long)getpid());
    if (fclose(file)) _exit(2);
    sleep_ms(HOLDER_LIFE_MS);
    _exit(0);
}

/* The PID the holder recorded once it had left the session, or 0. */
static pid_t pipe_holder_started(struct session *session, const char *path, long timeout_ms) {
    long long deadline = monotonic_ms() + timeout_ms;
    long pid = 0;
    while (pid <= 0 && monotonic_ms() < deadline) {
        FILE *file = fopen(path, "r");
        session_drain(session);
        if (file && (fscanf(file, "%ld", &pid) != 1 || fgetc(file) != '\n')) pid = 0;
        if (file) fclose(file);
        if (pid <= 0) sleep_ms(10);
    }
    return (pid_t)pid;
}

static bool pipe_holder_session(struct session *session, const char *tui, const char *hydra, const char *fake_bin,
                                const char *pids) {
    char script[4096], helper[PATH_MAX];
    const char *slash = strrchr(hydra, '/');
    bool opened;
    if (!slash || !test_program || !realpath(test_program, helper) ||
        snprintf(script, sizeof(script), "%.*s/holder-hydra.sh", (int)(slash - hydra), hydra) >= (int)sizeof(script)) return false;
    (void)setenv("HYDRA_TEST_HOLDER", helper, 1);
    (void)setenv("HYDRA_TEST_HOLDER_PIDS", pids, 1);
    opened = open_session(session, tui, script, fake_bin, 80, 24) == 0;
    (void)unsetenv("HYDRA_TEST_HOLDER");
    (void)unsetenv("HYDRA_TEST_HOLDER_PIDS");
    return opened;
}

/* Quitting stops the reads in flight and waits for them. A read whose output
 * is still held by a process outside its session (never signalled: it is not
 * the read's) must not hold up the quit: the wait is bounded. */
static void test_quit_with_held_output(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char pids[128];
    long long asked;
    pid_t holder;
    int status;
    snprintf(pids, sizeof(pids), "/tmp/hydra-holder-pid-%ld", (long)getpid());
    (void)unlink(pids);
    if (!result(pipe_holder_session(&session, tui, hydra, fake_bin, pids), "open held-output terminal")) return;
    result(wait_for_raw(&session), "held output reaches raw mode");
    /* The holder is started by the CLI the first refresh runs, after raw mode
     * and after git and the store read: the same wait as the capture owner's. */
    holder = pipe_holder_started(&session, pids, CAPTURE_OWNER_START_MS);
    result(holder > 0, "a descendant outside the read's session holds its output");
    write_input(session.master, "q", 1U);
    asked = monotonic_ms();
    status = wait_for_exit_within(&session, HOLDER_QUIT_BOUND_MS);
    if (!result(status == 0, "quit does not wait for output held outside the read's session"))
        printf("  exit status %d after %lld ms\n", status, monotonic_ms() - asked);
    result(holder > 0 && kill(holder, 0) == 0, "the process outside the session is not signalled");
    if (holder > 0) (void)kill(holder, SIGKILL);
    result(terminal_restored(&session), "held output quit restores terminal state");
    close_session(&session);
    (void)unlink(pids);
}

static void test_delayed_initial_snapshot(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    char output[65536] = "";
    size_t used = 0U;
    if (setenv("HYDRA_TEST_TUI_DELAY", "4", 1) == 0) {
        if (open_session(&session, tui, hydra, fake_bin, 80, 24) == 0) {
            result(wait_for_raw(&session), "delayed initial snapshot reaches raw mode before data");
            result(wait_for_marker_capture(&session, "Loading snapshot...", 1000, output, &used),
                   "delayed initial snapshot renders loading state");
            write_input(session.master, "?", 1U);
            result(wait_for_marker_capture(&session, "HELP", 1000, output, &used),
                   "delayed initial snapshot accepts input while loading");
            write_input(session.master, "?", 1U);
            output[0] = '\0'; used = 0U;
            result(wait_for_marker_capture(&session, "3 heads \xc2\xb7", 15000, output, &used),
                   "delayed initial snapshot eventually renders model data");
            write_input(session.master, "q", 1U);
            result(wait_for_exit(&session) == 0, "delayed initial snapshot quits cleanly");
            result(terminal_restored(&session), "delayed initial snapshot restores terminal");
            close_session(&session);
        } else result(false, "open delayed snapshot pseudo-terminal");
        (void)unsetenv("HYDRA_TEST_TUI_DELAY");
    } else result(false, "configure delayed snapshot fixture");
}

/* Like wait_for_exit, but keep what the session still writes while it ends. */
static int capture_exit(struct session *session, char *captured, size_t *used) {
    int attempt, status = 0;
    pid_t waited = 0;
    for (attempt = 0; attempt < 150 && waited != session->pid; attempt++) {
        char buffer[4096];
        ssize_t length;
        waited = waitpid(session->pid, &status, WNOHANG);
        /* A read returns no more than it was given room for; saying so lets
         * GCC -O3 see that capture_bytes stays inside this buffer. */
        while ((length = read_marker_output(session, buffer, sizeof(buffer))) > 0 && (size_t)length <= sizeof(buffer))
            capture_bytes(captured, used, buffer, (size_t)length);
        if (waited != session->pid) sleep_ms(20);
    }
    if (waited != session->pid) {
        kill(session->pid, SIGKILL);
        (void)waitpid(session->pid, &status, 0);
        return 254;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 255;
}

/* A crashed native TUI is never replaced by another interface: the dispatcher
 * resets the terminal, names the status on one line and exits with it. */
static void test_crash_report(const char *dispatch, const char *fake_bin) {
    static const char report[] = "\033[?25hError: native TUI exited unexpectedly with status 139";
    struct session session;
    char output[65536] = "";
    size_t used = 0U;
    const char *line;
    int status;
    if (dispatch == NULL || dispatch[0] == '\0') return;
    if (!result(open_session(&session, dispatch, "/usr/bin/false", fake_bin, 80, 24) == 0,
                "open native-crash pseudo-terminal")) return;
    result(wait_for_marker_capture(&session, report, 3000, output, &used),
           "native crash is reported with its exit status right after the terminal reset");
    result(strstr(output, "\033[?1000l\033[?1006l") != NULL, "native crash disables mouse reporting");
    status = capture_exit(&session, output, &used);
    result(status == 139, "native crash status is returned without waiting for input");
    line = strstr(output, report);
    result(line != NULL && line[sizeof(report) - 1U + strspn(line + sizeof(report) - 1U, "\r\n")] == '\0',
           "nothing follows the one-line crash report: no other interface starts");
    result(terminal_restored(&session), "native crash restores exact terminal state");
    close_session(&session);
}

static int measure_interactive(const char *tui, const char *hydra, const char *fake_bin) {
    struct session session;
    struct tms before, after;
    long ticks = sysconf(_SC_CLK_TCK);
    long long started, ready, ended;
    int status;
    (void)times(&before);
    started = monotonic_ms();
    if (open_session(&session, tui, hydra, fake_bin, 120, 40) != 0) return 1;
    if (!wait_for_marker(&session, "\xe2\x97\x86 hydra", 5000)) {
        kill(session.pid, SIGKILL); (void)waitpid(session.pid, NULL, 0); close_session(&session); return 1;
    }
    ready = monotonic_ms();
    sleep_ms(2200);
    session_drain(&session);
    write_input(session.master, "q", 1U);
    status = wait_for_exit(&session);
    ended = monotonic_ms();
    (void)times(&after);
    close_session(&session);
    if (status != 0 || ticks <= 0) return 1;
    printf("{\"schema_version\":1,\"benchmark\":\"native-tui-interactive\","
           "\"startup_ms\":%lld,\"window_ms\":%lld,\"cpu_ms\":%ld}\n",
           ready - started, ended - ready,
           (long)(((after.tms_cutime - before.tms_cutime) + (after.tms_cstime - before.tms_cstime)) * 1000L / ticks));
    return 0;
}

#include "test_tui_visualization.inc"
#include "test_tui_attention.inc"
#include "test_tui_review.inc"
#include "test_tui_measure.inc"
#include "test_tui_layout.inc"
#include "test_tui_remote.inc"

/* Feed the raw PTY stream into a persistent emulator so a marker that spans
 * text the incremental presenter left unchanged is still observable. */
static void session_feed(struct session *session, const char *bytes, size_t length) {
    struct measure_screen *screen = session->screen;
    if (!screen) {
        screen = measure_screen_create(MEASURE_COLUMNS, MEASURE_ROWS);
        session->screen = screen;
        if (!screen) return;
    }
    kt_term_feed(&screen->terminal, bytes, length);
}

/* Drain pending PTY output into the emulator without blocking. */
static void session_drain(struct session *session) {
    char buffer[4096];
    ssize_t length;
    while ((length = read(session->master, buffer, sizeof(buffer))) > 0)
        session_feed(session, buffer, (size_t)length);
}

static int screen_text_row(const struct measure_screen *screen, const char *text);

static bool session_visible(struct session *session, const char *text) {
    return session->screen && screen_text_row(session->screen, text) >= 0;
}

static int screen_text_row(const struct measure_screen *screen, const char *text) {
    const struct kt_canvas *canvas = screen->terminal.alternate_active ?
        &screen->terminal.alternate.canvas : &screen->terminal.primary.canvas;
    for (int y = 0; y < canvas->height; y++) {
        char line[MEASURE_COLUMNS + 1];
        for (int x = 0; x < canvas->width; x++) {
            uint32_t glyph = canvas->cells[(size_t)y * (size_t)canvas->stride + (size_t)x].glyph;
            line[x] = glyph >= 32 && glyph <= 126 ? (char)glyph : ' ';
        }
        line[canvas->width] = '\0';
        if (strstr(line, text)) return y;
    }
    return -1;
}

/* Whether the emulated screen shows the selection bar (U+258C) on the row
 * that names text: the incremental presenter may redraw only part of that
 * row, so the stream alone cannot say. */
static bool screen_selected(const struct measure_screen *screen, const char *text) {
    const struct kt_canvas *canvas = screen->terminal.alternate_active ?
        &screen->terminal.alternate.canvas : &screen->terminal.primary.canvas;
    int y = screen_text_row(screen, text), x;
    if (y < 0) return false;
    for (x = 0; x < canvas->width; x++)
        if (canvas->cells[(size_t)y * (size_t)canvas->stride + (size_t)x].glyph == 0x258CU) return true;
    return false;
}

/* The screen as text on stderr, for a check that failed on a runner where
 * nobody can watch the terminal. */
static void session_dump(struct session *session) {
    const struct measure_screen *screen = session->screen;
    const struct kt_canvas *canvas;
    if (!screen) return;
    canvas = screen->terminal.alternate_active ? &screen->terminal.alternate.canvas : &screen->terminal.primary.canvas;
    for (int y = 0; y < canvas->height; y++) {
        char line[MEASURE_COLUMNS + 1];
        int x;
        for (x = 0; x < canvas->width && x < MEASURE_COLUMNS; x++) {
            uint32_t glyph = canvas->cells[(size_t)y * (size_t)canvas->stride + (size_t)x].glyph;
            line[x] = glyph >= 32 && glyph <= 126 ? (char)glyph : (glyph ? '#' : ' ');
        }
        line[x] = '\0';
        fprintf(stderr, "  | %s\n", line);
    }
}

static bool wait_for_selected(struct session *session, const char *text, long timeout_ms) {
    long long deadline = monotonic_ms() + timeout_ms;
    while (monotonic_ms() < deadline) {
        char bytes[4096];
        ssize_t length = read_marker_output(session, bytes, sizeof(bytes));
        if (session->screen && screen_selected(session->screen, text)) return true;
        if (length <= 0) sleep_ms(10);
    }
    fprintf(stderr, "  no row selected with \"%s\"; the screen:\n", text);
    session_dump(session);
    return false;
}

/* Workspace redraws can place cursor controls between the words of a label. */
static bool wait_for_screen_text(struct session *session, const char *text, int columns, int rows, long timeout_ms) {
    struct measure_screen *screen = measure_screen_create(columns, rows);
    long long deadline = monotonic_ms() + timeout_ms;
    bool found = false;
    if (!screen) return false;
    while (!found && monotonic_ms() < deadline) {
        char bytes[4096]; ssize_t length = read_marker_output(session, bytes, sizeof(bytes));
        if (length > 0) kt_term_feed(&screen->terminal, bytes, (size_t)length);
        else sleep_ms(10);
        found = screen_text_row(screen, text)>=0;
    }
    free(screen);
    return found;
}

/* Both texts are on the emulated screen, the first on an earlier row. */
static bool screen_row_order(struct session *session, const char *first, const char *second) {
    long long deadline = monotonic_ms() + 1000;
    while (monotonic_ms() < deadline) {
        char bytes[4096]; ssize_t length = read_marker_output(session, bytes, sizeof(bytes));
        if (length <= 0) sleep_ms(10);
        if (session->screen) {
            int row = screen_text_row(session->screen, first);
            if (row >= 0 && screen_text_row(session->screen, second) > row) return true;
        }
    }
    return false;
}

/* Inbox lists by section, so a pure reorder of the snapshot keeps the rows
 * where they were: the approval in Decisions above the result to review.
 * Wait for that applied frame before sending navigation. */
static bool wait_for_attention_order(struct session *session) {
    /* Use the session's persistent emulator: a fresh one would only receive the
     * incremental presenter's changed cells, never the unchanged rows. */
    long long deadline = monotonic_ms() + 3000;
    while (monotonic_ms() < deadline) {
        char bytes[4096]; ssize_t length = read_marker_output(session, bytes, sizeof(bytes));
        if (length <= 0) sleep_ms(10);
        if (session->screen) {
            int first = screen_text_row(session->screen, "Approve S-1: T-1");
            if (first >= 0 && screen_text_row(session->screen, "Result ready: T-2") > first &&
                screen_text_row(session->screen, "Decisions 3") >= 0 && screen_text_row(session->screen, "Repairs 3") >= 0) return true;
        }
    }
    return false;
}

/* Started by a fixture as its child, not as the test: the child's exit
 * status, or -1. */
static int fixture_child_mode(int argc, char **argv) {
    if (argc == 6 && !strcmp(argv[1], "--review-cancel-owner")) return review_cancel_owner(argv[2], argv[3], argv[4], argv[5]);
    if (argc == 3 && !strcmp(argv[1], "--pipe-holder")) return pipe_holder(argv[2]);
    return -1;
}

static int special_test_mode(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--item10-semantic-controls")) return measure_semantic_controls();
    if (argc == 7 && !strcmp(argv[1], "--item10-session")) return measure_session(argv[2], argv[3], argv[4], argv[5], argv[6]);
    int child = fixture_child_mode(argc, argv);
    if (child >= 0) return child;
    if (argc == 4 && strcmp(argv[1], "--i1-measure") == 0) {
        unsigned heads;
        if (!measure_unsigned(argv[2], &heads) || heads == 0U || heads > 10U) return 2;
        return measure_i1(getenv("HYDRA_TUI_BIN") ? getenv("HYDRA_TUI_BIN") : argv[0], heads, argv[3]);
    }
    if (argc == 5 && strcmp(argv[1], "--measure") == 0) {
        return measure_interactive(argv[2], argv[3], argv[4]);
    }
    return -1;
}

/* The groups HYDRA_TEST_ONLY names; each runs its cases in order. */
typedef void (*pty_case)(const char *, const char *, const char *);
static int selected_tests(const char *only, char **argv) {
    static const struct { const char *name; pty_case cases[3]; } groups[] = {
        {"layout", {test_workspace_layout, test_workspace_enter, NULL}},
        {"mouse", {test_mouse, NULL, NULL}},
        {"visualization", {test_visualization, test_visualization_short, test_visualization_hosts}},
        {"details", {test_details_agent_exited, NULL, NULL}},
        {"attention", {test_attention, test_inbox_decisions, NULL}},
        {"interaction", {test_small_list, test_interaction, NULL}},
        {"stack", {test_small_stack, NULL, NULL}},
        {"themes", {test_themes, NULL, NULL}},
        {"signals", {test_child_signals, NULL, NULL}},
        {"held-output", {test_quit_with_held_output, NULL, NULL}},
        {"land", {test_inbox_land, NULL, NULL}},
        {"remote", {test_remote_side_by_side, test_remote_actions, test_remote_stale_and_disconnected}},
    };
    size_t i, j;
    for (i = 0; i < sizeof(groups) / sizeof(groups[0]); i++) {
        if (strcmp(only, groups[i].name)) continue;
        for (j = 0; j < 3 && groups[i].cases[j]; j++) groups[i].cases[j](argv[1], argv[2], argv[3]);
    }
    printf("Selected tests: %d passed, %d failed\n", tests - failures, failures);
    return failures ? 1 : 0;
}

static void set_fixture_dir(const char *hydra) {
    const char *slash = strrchr(hydra, '/');
    snprintf(fixture_dir, sizeof(fixture_dir), "%.*s", slash ? (int)(slash - hydra) : 1, slash ? hydra : ".");
    store_owner = getpid();
}

static int remote_only_tests(char **argv) {
    test_remote_side_by_side(argv[1], argv[2], argv[3]);
    test_remote_actions(argv[1], argv[2], argv[3]);
    test_remote_stale_and_disconnected(argv[1], argv[2], argv[3]);
    test_inbox_remote_decision(argv[1], argv[2], argv[3]);
    printf("Native remote workspace tests: %d passed, %d failed\n", tests - failures, failures);
    return failures ? 1 : 0;
}

static int lifecycle_only_tests(char **argv) {
    test_review_cancellation(argv[1], argv[2], argv[0]);
    test_fleet_attach(argv[1], argv[2], argv[3]);
    printf("Native lifecycle tests: %d passed, %d failed\n", tests - failures, failures);
    return failures ? 1 : 0;
}

/* The preflight cases that need a CLI which does not answer, when one is named. */
static void slow_preflight_tests(char **argv, const char *timeout_pids) {
    (void)setenv("HYDRA_TEST_PID_FILE", timeout_pids, 1);
    if (getenv("HYDRA_TEST_SLOW_HYDRA") != NULL) {
        (void)unlink(timeout_pids);
        test_preflight_failure(argv[1], getenv("HYDRA_TEST_SLOW_HYDRA"), argv[3], 80, 24, 0,
                               true, "state read timed out",
                               timeout_pids, true,
                               "a CLI that does not answer the snapshot leaves raw mode responsive");
    }
    if (getenv("HYDRA_TEST_EOF_HYDRA") != NULL) {
        (void)unlink(timeout_pids);
        test_preflight_failure(argv[1], getenv("HYDRA_TEST_EOF_HYDRA"), argv[3], 80, 24, 0,
                               true, "state read timed out",
                               timeout_pids, false,
                               "a CLI that closes its output without ending leaves raw mode responsive");
    }
    (void)unsetenv("HYDRA_TEST_PID_FILE");
}

static void screen_tests(char **argv) {
    test_themes(argv[1], argv[2], argv[3]);
    test_mouse(argv[1], argv[2], argv[3]);
    test_visualization(argv[1], argv[2], argv[3]);
    test_visualization_short(argv[1], argv[2], argv[3]);
    test_details_agent_exited(argv[1], argv[2], argv[3]);
    test_visualization_refresh(argv[1], argv[2], argv[3]);
    test_visualization_hosts(argv[1], argv[2], argv[3]);
    test_attention(argv[1], argv[2], argv[3]);
    test_attention_clients(argv[1], argv[2], argv[3]);
    test_attention_failure(argv[1], argv[2], argv[3]);
    test_inbox_decisions(argv[1], argv[2], argv[3]);
    test_inbox_restart(argv[1], argv[2], argv[3]);
    test_inbox_land(argv[1], argv[2], argv[3]);
    test_help_scroll(argv[1], argv[2], argv[3]);
}

static void review_and_remote_tests(char **argv) {
    test_review_navigation(argv[1], argv[2]);
    test_review_stale(argv[1], argv[2]);
    test_review_narrow(argv[1], argv[2]);
    test_review_cancellation(argv[1], argv[2], argv[0]);
    test_fleet_attach(argv[1], argv[2], argv[3]);
    test_remote_side_by_side(argv[1], argv[2], argv[3]);
    test_remote_actions(argv[1], argv[2], argv[3]);
    test_remote_stale_and_disconnected(argv[1], argv[2], argv[3]);
    test_inbox_remote_decision(argv[1], argv[2], argv[3]);
}

static void workspace_and_signal_tests(char **argv) {
    test_workspace_layout(argv[1], argv[2], argv[3]);
    test_workspace_enter(argv[1], argv[2], argv[3]);
    test_small_stack(argv[1], argv[2], argv[3]);
    test_small_list(argv[1], argv[2], argv[3]);
    test_interaction(argv[1], argv[2], argv[3]);
    test_palette(argv[1], argv[2], argv[3]);
    test_child_signals(argv[1], argv[2], argv[3]);
    test_recovery_actions(argv[1], argv[2], argv[3]);
    test_signal(argv[1], argv[2], argv[3], SIGINT, "SIGINT");
    test_signal(argv[1], argv[2], argv[3], SIGTERM, "SIGTERM");
    test_signal(argv[1], argv[2], argv[3], SIGHUP, "SIGHUP");
    test_signal_ignored_at_start(argv[1], argv[2], argv[3]);
}

static void failure_tests(char **argv) {
    char timeout_pids[128];
    test_preflight_failure(argv[1], argv[2], argv[3], 39, 9, 3, false,
                           "state read", NULL, false,
                           "narrow terminal fails before raw mode");
    test_failing_cli(argv[1], argv[3]);
    snprintf(timeout_pids, sizeof(timeout_pids), "/tmp/hydra-timeout-pids-%ld", (long)getpid());
    (void)unlink(timeout_pids);
    slow_preflight_tests(argv, timeout_pids);
    (void)unlink(timeout_pids);
}

static void ending_tests(char **argv) {
    test_quit_with_held_output(argv[1], argv[2], argv[3]);
    test_delayed_initial_snapshot(argv[1], argv[2], argv[3]);
    test_crash_report(getenv("HYDRA_TEST_CRASH_DISPATCH"), argv[3]);
}

/* Every case, or the part HYDRA_TEST_PART names: the parts share nothing, so
 * make test-tui-pty runs them side by side. Together they are every case. */
static int all_tests(char **argv) {
    static const struct { const char *name; void (*run)(char **); } parts[] = {
        {"screens", screen_tests}, {"review", review_and_remote_tests}, {"workspace", workspace_and_signal_tests},
        {"failures", failure_tests}, {"endings", ending_tests},
    };
    const char *part = getenv("HYDRA_TEST_PART");
    size_t i;
    int ran = 0;
    printf("Running native TUI pseudo-terminal tests...\n");
    test_session_failure();
    for (i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        if (part && strcmp(part, parts[i].name)) continue;
        parts[i].run(argv);
        ran++;
    }
    if (!ran) { fprintf(stderr, "test-tui-pty: no part named %s\n", part); return 2; }
    printf("Tests: %d, Failed: %d\n", tests, failures);
    return failures == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    int special;
    (void)setvbuf(stdout, NULL, _IOLBF, 0U);
    test_program = argv[0];
    special = special_test_mode(argc, argv);
    if (special >= 0) return special;
    if (argc != 4) {
        fprintf(stderr, "usage: test-tui-pty TUI FAKE_HYDRA FAKE_BIN\n");
        return 2;
    }
    set_fixture_dir(argv[2]);
    if (getenv("HYDRA_TEST_REVIEW_ONLY")) return review_tests_only(argv[1], argv[2], argv[0]);
    if (getenv("HYDRA_TEST_REMOTE_ONLY")) return remote_only_tests(argv);
    /* One group of cases by name, for working on it: HYDRA_TEST_ONLY=layout. */
    if (getenv("HYDRA_TEST_ONLY")) return selected_tests(getenv("HYDRA_TEST_ONLY"), argv);
    if (getenv("HYDRA_TEST_LIFECYCLE_ONLY")) return lifecycle_only_tests(argv);
    return all_tests(argv);
}
