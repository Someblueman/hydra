/* A disk that fills up. Between write_limit_on and write_limit_off a write to
 * a regular file past `bytes` is refused (EFBIG, with SIGXFSZ ignored), as a
 * full disk returns ENOSPC; zero refuses every write. Assert and print nothing
 * in between: the test's own output may be a regular file. The functions are
 * inline because not every test uses all of them. */
#include <assert.h>
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>

struct write_limit { struct rlimit saved; void (*previous)(int); };
static inline void write_limit_on(struct write_limit *limit, rlim_t bytes) {
    struct rlimit limited;
    assert(!getrlimit(RLIMIT_FSIZE, &limit->saved));
    limited = limit->saved; limited.rlim_cur = bytes;
    limit->previous = signal(SIGXFSZ, SIG_IGN);
    assert(limit->previous != SIG_ERR && !setrlimit(RLIMIT_FSIZE, &limited));
}
static inline void write_limit_off(const struct write_limit *limit) {
    if (setrlimit(RLIMIT_FSIZE, &limit->saved)) abort();
    (void)signal(SIGXFSZ, limit->previous);
}
/* Entries of a directory, "." and ".." included. */
static inline size_t entries(const char *dir) {
    DIR *stream = opendir(dir);
    size_t count = 0;
    assert(stream);
    while (readdir(stream)) count++;
    closedir(stream);
    return count;
}
static inline void expect_text(const char *path, const char *expected) {
    char *text = f_read(path, 100);
    if (!text || strcmp(text, expected)) fprintf(stderr, "%s: \"%s\" (want \"%s\")\n", path, text ? text : "(unreadable)", expected);
    assert(text && !strcmp(text, expected));
    free(text);
}
