#define _XOPEN_SOURCE 700
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "internal.h"
#include "worktree_look.h"
#include <dirent.h>
#include <signal.h>
/* Whether a worktree has to be counted again (snapshot.c). git status reads
 * the whole worktree, so a refresh first looks at what is cheap to see:
 *
 *   - the worktree's index and HEAD: a commit, a checkout, a staged change;
 *   - the head's records in the store: everything Hydra records for a head;
 *   - `hydra exec` runs, which workflow steps use too: a command that writes
 *     files need not print anything;
 *   - the head's terminal: an agent that works prints.
 *
 * What none of these shows is a change made silently from outside, such as a
 * file saved in an editor. For that the worktree is read every few seconds
 * whatever the look says. */

/* A run that has not recorded its first worker yet is taken as at work for
 * this long. */
#define EXEC_STARTING_SECONDS 30

/* The index and HEAD of a worktree: a linked worktree's .git is a file that
 * names its directory. Stamps of what cannot be found are all zero. */
static void worktree_stamps(const char *worktree, struct store_stamp *index, struct store_stamp *head) {
    char dotgit[STORE_PATH], line[STORE_PATH], directory[STORE_PATH] = "", path[STORE_PATH];
    struct stat info;
    store_path(dotgit, sizeof(dotgit), "%s/.git", worktree);
    if (stat(dotgit, &info) == 0 && S_ISDIR(info.st_mode)) copy_text(directory, sizeof(directory), dotgit);
    else if (store_first_line(dotgit, line, sizeof(line)) && !strncmp(line, "gitdir: ", 8)) {
        if (line[8] == '/') copy_text(directory, sizeof(directory), line + 8);
        else store_path(directory, sizeof(directory), "%s/%s", worktree, line + 8);
    }
    store_path(path, sizeof(path), "%s/index", directory);
    (void)store_stamp(directory[0] ? path : "", index);
    store_path(path, sizeof(path), "%s/HEAD", directory);
    (void)store_stamp(directory[0] ? path : "", head);
}

/* ---- hydra exec ----------------------------------------------------------- */

/* A run lists its workers in worker-pids and removes the file when all have
 * ended. One that was killed leaves the file, with processes that are gone. */
static bool exec_at_work(const char *path) {
    struct stat info;
    char line[64];
    FILE *file;
    bool alive = false;
    if (stat(path, &info) != 0) return false;
    if (time(NULL) - info.st_mtime < EXEC_STARTING_SECONDS) return true;
    file = fopen(path, "r");
    if (!file) return false;
    while (!alive && fgets(line, sizeof(line), file)) {
        long pid = strtol(line, NULL, 10);
        alive = pid > 1 && (kill((pid_t)pid, 0) == 0 || errno == EPERM);
    }
    fclose(file);
    return alive;
}

static bool any_exec_at_work(const char *directory) {
    DIR *runs = opendir(directory);
    struct dirent *run;
    char path[STORE_PATH];
    bool found = false;
    if (!runs) return false;
    while (!found && (run = readdir(runs)) != NULL) {
        if (strncmp(run->d_name, "run_", 4)) continue;
        store_path(path, sizeof(path), "%s/%s/worker-pids", directory, run->d_name);
        found = exec_at_work(path);
    }
    closedir(runs);
    return found;
}

/* The runs directory changes when a run begins; the runs in it are looked at
 * only then and while one is at work, not at every refresh. */
static void exec_look(const struct store_head *head, const struct worktree_look *before, struct worktree_look *now) {
    static const char heads[] = "/heads/";
    char directory[STORE_PATH], project[STORE_PATH];
    size_t length = strlen(head->head_dir), id = strlen(head->head_id) + sizeof(heads) - 1U;
    if (!length || length <= id || length >= sizeof(project)) return;
    memcpy(project, head->head_dir, length - id);
    project[length - id] = '\0';
    store_path(directory, sizeof(directory), "%s/exec", project);
    if (!store_stamp(directory, &now->execs)) return;
    if (before->exec_open || !store_stamp_equal(&before->execs, &now->execs)) now->exec_open = any_exec_at_work(directory);
}

/* ---- the head's records ---------------------------------------------------- */

static void mix(unsigned long long *hash, const void *bytes, size_t length) {
    const unsigned char *at = bytes;
    while (length--) { *hash ^= *at++; *hash *= 1099511628211ULL; }
}

static unsigned long long records_hash(const struct store_head *h) {
    const char *texts[] = {h->instance, h->desired, h->declared, h->observed, h->agent_exit, h->waiting, h->adapter};
    const unsigned counts[] = {h->events, h->signals, h->messages, h->claims, h->scopes, h->queue, h->resources, h->gates, h->approved};
    unsigned long long hash = 1469598103934665603ULL;
    size_t i;
    for (i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) mix(&hash, texts[i], strlen(texts[i]) + 1U);
    mix(&hash, counts, sizeof(counts));
    return hash;
}

/* ---- the look --------------------------------------------------------------- */

void worktree_look(const struct store_head *head, const struct worktree_look *before, struct worktree_look *now) {
    memset(now, 0, sizeof(*now));
    now->wall = time(NULL);
    (void)clock_gettime(CLOCK_MONOTONIC, &now->taken);
    now->records = records_hash(head);
    exec_look(head, before, now);
    worktree_stamps(head->worktree, &now->index, &now->head);
}

bool worktree_look_same(const struct worktree_look *before, const struct worktree_look *now) {
    return !before->exec_open && !now->exec_open && before->records == now->records &&
           store_stamp_equal(&before->index, &now->index) && store_stamp_equal(&before->head, &now->head) &&
           store_stamp_equal(&before->execs, &now->execs);
}

/* A session's line in tmux's answer, or NULL. */
static const char *session_line(const char *sessions, const char *session) {
    size_t length = strlen(session);
    const char *line;
    for (line = sessions; *line; line += strcspn(line, "\n"), line += *line == '\n')
        if (!strncmp(line, session, length) && (line[length] == ':' || line[length] == '\n' || !line[length])) return line;
    return NULL;
}

bool worktree_terminal_silent(const char *sessions, const char *session, time_t since) {
    const char *at;
    bool timed = false;
    if (!sessions || !session[0]) return false;
    at = session_line(sessions, session);
    if (!at) return true;
    at += strlen(session);
    if (*at == ':') at++;
    while (*at >= '0' && *at <= '9') {
        char *end;
        /* tmux counts in seconds: output in the second of the look may have
         * come after it. */
        if (strtoll(at, &end, 10) >= (long long)since) return false;
        timed = true;
        at = *end == ' ' ? end + 1 : end;
    }
    return timed;
}
