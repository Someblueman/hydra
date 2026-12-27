#define _POSIX_C_SOURCE 200809L
#include "libhydra.h"
#include "hydra_statistics.h"
#include "hydra_usage.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static void usage(FILE *out) {
    fputs("usage: hydra-core [--version|--protocol-version|validate-events <file>|snapshot <root>|statistics-json <feed>|statistics-compare <left> <right> [--format json|text]|agent-usage claude|codex <since> <directory> <file>...|agent-limits claude|merge|claude-status-line command|options <settings>...|copy <max-bytes>]\n", out);
}

static int statistics_command(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "statistics-json")) return hs_statistics_cli_json(argv[2], stdout, stderr);
    if ((argc == 4 || argc == 6) && !strcmp(argv[1], "statistics-compare")) {
        if (argc == 6 && (strcmp(argv[4], "--format") || (strcmp(argv[5], "json") && strcmp(argv[5], "text")))) return -1;
        return hs_statistics_cli_compare(argv[2], argv[3], argc == 6 && !strcmp(argv[5], "text"), stdout, stderr);
    }
    return -1;
}

static int usage_command(int argc, char **argv) {
    char *end;
    unsigned long long since;
    if (argc == 3 && !strcmp(argv[1], "agent-limits") && !strcmp(argv[2], "claude"))
        return hydra_usage_status(stdin, (unsigned long long)time(NULL), stdout);
    if (argc == 3 && !strcmp(argv[1], "agent-limits") && !strcmp(argv[2], "merge")) return hydra_usage_merge(stdin, stdout);
    if (argc >= 4 && !strcmp(argv[1], "claude-status-line") && (!strcmp(argv[2], "command") || !strcmp(argv[2], "options")))
        return hydra_usage_status_line(!strcmp(argv[2], "options"), argv + 3, argc - 3, stdout);
    if (argc < 6 || strcmp(argv[1], "agent-usage")) return -1;
    since = strtoull(argv[3], &end, 10);
    if (!argv[3][0] || *end) return -1;
    return hydra_usage_agent(argv[2], since, argv[4], argv + 5, argc - 5, stdout, stderr);
}

static int information_command(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--protocol-version") == 0) {
        printf("%d\n", HYDRA_PROTOCOL_VERSION);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("Hydra core %s protocol %d\n", HYDRA_CORE_VERSION, HYDRA_PROTOCOL_VERSION);
        return 0;
    }
    return -1;
}

static bool write_whole(const char *bytes, size_t length) {
    while (length) {
        ssize_t put = write(STDOUT_FILENO, bytes, length);
        if (put < 0 && errno != EINTR) return false;
        if (put < 0) continue;
        bytes += put;
        length -= (size_t)put;
    }
    return true;
}

static ssize_t read_some(char *bytes, size_t capacity) {
    ssize_t got;
    do got = read(STDIN_FILENO, bytes, capacity);
    while (got < 0 && errno == EINTR);
    return got;
}

/* Copies at most `limit` bytes of stdin to stdout as they arrive, unlike
 * `head -c`, which keeps short output back until its buffer is full. */
static int copy_command(const char *limit) {
    char buffer[65536], *end;
    unsigned long long left = strtoull(limit, &end, 10);
    if (limit[0] < '0' || limit[0] > '9' || *end) return -1;
    while (left) {
        ssize_t got = read_some(buffer, left < sizeof(buffer) ? (size_t)left : sizeof(buffer));
        if (got <= 0) return got ? 1 : 0;
        if (!write_whole(buffer, (size_t)got)) return 1;
        left -= (unsigned long long)got;
    }
    return 0;
}

static int data_command(int argc, char **argv) {
    if (argc == 3 && strcmp(argv[1], "validate-events") == 0) {
        if (hydra_validate_events(argv[2], stderr) != 0) return 1;
        fputs("{\"protocol_version\":1,\"ok\":true,\"validation\":\"events-v1\"}\n", stdout);
        return 0;
    }
    if (argc == 3 && strcmp(argv[1], "copy") == 0) return copy_command(argv[2]);
    if (argc == 3 && strcmp(argv[1], "snapshot") == 0) {
        return hydra_write_snapshot(argv[2], stdout, stderr) == 0 ? 0 : 1;
    }
    return -1;
}

int main(int argc, char **argv) {
    int result = information_command(argc, argv);
    if (result < 0) result = statistics_command(argc, argv);
    if (result < 0) result = usage_command(argc, argv);
    if (result < 0) result = data_command(argc, argv);
    if (result >= 0) return fflush(stdout) || ferror(stdout) ? 1 : result;
    usage(stderr);
    return 2;
}
