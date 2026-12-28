#define _XOPEN_SOURCE 700
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/state/verify.h"
#include "fleet/support/files.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

/* --- a copy of a directory tree --- */

static bool gone(void) { return errno == ENOENT; }
static bool bytes_copy(int from, int to) {
    char part[65536]; ssize_t got;
    while ((got = read(from, part, sizeof(part))) > 0 || (got < 0 && errno == EINTR))
        if (got > 0 && f_write_all(to, part, (size_t)got)) return false;
    return !got;
}
/* A file that is gone by now was the temporary one of a writer. */
static bool file_copy(const char *from, const char *to, mode_t mode) {
    int in = open(from, O_RDONLY | O_CLOEXEC | O_NOFOLLOW), out; bool copied;
    if (in < 0) return gone();
    if ((out = open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)) < 0) { (void)close(in); return false; }
    copied = bytes_copy(in, out) && !fchmod(out, mode & 0777) && !fsync(out);
    if (close(out)) copied = false;
    (void)close(in);
    return copied;
}
static bool link_copy(const char *from, const char *to) {
    char target[F_PATH]; ssize_t length = readlink(from, target, sizeof(target));
    if (length < 0) return gone();
    if ((size_t)length >= sizeof(target)) return false;
    target[length] = '\0';
    return !symlink(target, to);
}
static bool tree_copy(const char *from, const char *to);
static bool entries_copy(DIR *directory, const char *from, const char *to) {
    struct dirent *entry; char source[F_PATH], target[F_PATH];
    while ((entry = readdir(directory))) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (f_path(source, sizeof(source), from, entry->d_name) || f_path(target, sizeof(target), to, entry->d_name) || !tree_copy(source, target)) return false;
    }
    return true;
}
/* Sockets and pipes hold no state and are left out. */
static bool tree_copy(const char *from, const char *to) {
    struct stat info; DIR *directory; bool copied;
    if (lstat(from, &info)) return gone();
    if (S_ISLNK(info.st_mode)) return link_copy(from, to);
    if (S_ISREG(info.st_mode)) return file_copy(from, to, info.st_mode);
    if (!S_ISDIR(info.st_mode)) return true;
    if (!(directory = opendir(from))) return gone();
    copied = !mkdir(to, 0700) && entries_copy(directory, from, to) && !chmod(to, info.st_mode & 0777);
    (void)closedir(directory);
    return copied;
}

/* --- backup --- */

static int refuse(const char *what, const char *path) {
    fprintf(stderr, "Error: %s%s\n", what, path);
    return 1;
}
static bool backup_place(char place[F_PATH]) {
    char stamp[32]; time_t now = time(NULL); struct tm local;
    return localtime_r(&now, &local) && strftime(stamp, sizeof(stamp), "%Y%m%dT%H%M%S", &local) && !f_path(place, F_PATH, f_home, "backups") && !f_mkdirs(place) &&
        !f_format(place, F_PATH, "%s/backups/state-%s-%ld.XXXXXX", f_home, stamp, (long)getpid()) && mkdtemp(place);
}
int state_backup(void) {
    char state[F_PATH], place[F_PATH], copy[F_PATH], marker[F_PATH]; struct stat info;
    if (f_path(state, sizeof(state), f_home, "state") || stat(state, &info) || !S_ISDIR(info.st_mode)) return refuse("there is no state to back up in ", f_home);
    if (!backup_place(place)) return refuse("cannot make a directory for the backup in ", f_home);
    /* Nothing here reads the marker. Hydra 4.0.0 refuses to roll back a backup
     * without it, for a user who goes back to that release. */
    if (f_path(marker, sizeof(marker), place, "map.absent") || f_write(marker, "", 0, true) || f_path(copy, sizeof(copy), place, "state") || !tree_copy(state, copy)) {
        (void)f_remove_tree(place);
        return refuse("cannot copy the state in ", f_home);
    }
    printf("Backup: %s\n", place);
    return 0;
}

/* --- rollback --- */

struct held { char **names; size_t count, room; };
static bool hold(struct held *held, const char *kind, const char *project, const char *head) {
    char name[256], *own;
    if (held->count == held->room) {
        char **grown = realloc(held->names, (held->room = held->room * 2 + 64) * sizeof(*grown));
        if (!grown) return false;
        held->names = grown;
    }
    if (f_format(name, sizeof(name), "%s%s%s%s", kind, project, *head ? "_" : "", head) || !(own = strdup(name))) return false;
    if (!f_lock(name, "state rollback barrier")) { free(own); return false; }
    held->names[held->count++] = own;
    return true;
}
static void let_go(struct held *held) {
    for (size_t i = 0; i < held->count; i++) { f_unlock(held->names[i]); free(held->names[i]); }
    free(held->names);
}
static bool hold_project(struct held *held, const char *projects, const char *project) {
    char place[F_PATH], directory[F_PATH]; struct f_names heads; bool all;
    if (!f_id(project) || !hold(held, "project_", project, "") || !hold(held, "state_", project, "") ||
        f_path(place, sizeof(place), projects, project) || f_path(directory, sizeof(directory), place, "heads")) return false;
    all = f_names_load(&heads, directory, "head_");
    for (size_t i = 0; all && i < heads.count; i++)
        if (f_id(heads.names[i]) && f_record_directory(directory, heads.names[i])) all = hold(held, "events_", project, heads.names[i]);
    f_names_free(&heads);
    return all;
}
/* Every lock that a writer of state takes, and that of a rollback itself. */
static bool hold_all(struct held *held) {
    char directory[F_PATH]; struct f_names projects; bool all;
    if (!hold(held, "state_rollback", "", "") || f_path(directory, sizeof(directory), f_state_root(), "projects")) return false;
    all = f_names_load(&projects, directory, "project_");
    for (size_t i = 0; all && i < projects.count; i++)
        if (f_record_directory(directory, projects.names[i])) all = hold_project(held, directory, projects.names[i]);
    f_names_free(&projects);
    return all;
}
/* The copy is made beside the state first, so that two renames are all that
 * happens to the state itself. */
static bool replace(const char *backup, const char *state) {
    char stage[F_PATH], from[F_PATH], fresh[F_PATH], previous[F_PATH]; bool had, done;
    if (f_path(from, sizeof(from), backup, "state") || f_path(stage, sizeof(stage), f_home, ".state-rollback.XXXXXX") || !mkdtemp(stage)) return false;
    done = !f_path(fresh, sizeof(fresh), stage, "restored-state") && !f_path(previous, sizeof(previous), stage, "previous-state") && tree_copy(from, fresh);
    had = done && !rename(state, previous);
    if (done && !had && !gone()) done = false;
    if (done && rename(fresh, state)) {
        done = false;
        /* Without its place back the old state stays where it is: never removed. */
        if (had && rename(previous, state)) { fprintf(stderr, "Error: the state is in %s\n", previous); return false; }
    }
    (void)f_remove_tree(stage);
    return done;
}
int state_rollback(const char *backup) {
    char backups[F_PATH], state[F_PATH], *whole = realpath(backup, NULL); const char *name = whole ? strrchr(whole, '/') : NULL; struct held held = {0}; bool own, done = false;
    if (f_path(backups, sizeof(backups), f_home, "backups/") || f_path(state, sizeof(state), f_home, "state")) { free(whole); return 1; }
    own = !strncmp(whole ? whole : backup, backups, strlen(backups)) && (!whole || (name == whole + strlen(backups) - 1 && !strncmp(name, "/state-", 7)));
    free(whole);
    if (!own) { fprintf(stderr, "Error: backup must be under %s\n", backups); return 1; }
    if (!f_record_directory(f_home, "backups") || access(backup, F_OK)) return refuse("backup does not exist: ", backup);
    if (!f_record_directory(backup, "state")) return refuse("backup is incomplete: ", backup);
    /* Only the state tree comes back. A backup made by 4.0.0 may also hold
     * "map", a copy of the Hydra 1.x session map; no release since 2.0 reads it. */
    if (!hold_all(&held)) fputs("Error: state rollback requires idle state writers\nNext: run hydra state rollback again when no other hydra command changes the state\n", stderr);
    else if (!(done = replace(backup, state))) fprintf(stderr, "Error: cannot restore the state from %s; the current state is unchanged\n", backup);
    let_go(&held);
    if (done) printf("Rolled back state from %s\n", backup);
    return done ? 0 : 1;
}
