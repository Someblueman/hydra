#include "fleet/claims/claims.h"
#include "fleet/state/locks.h"
#include "fleet/state/project.h"
#include "fleet/state/stage.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static bool number(const char *text) { return *text && strspn(text, "0123456789") == strlen(text); }
/* An expired claim is never extended, so this needs no lock. */
static bool expired(const char *claim) {
    char *expires = f_record_text(claim, "expires-at"); bool over = expires && number(expires) && strtoll(expires, NULL, 10) <= (long long)time(NULL);
    free(expires);
    return over;
}
enum { HEAD, PATTERN, ACCESS, EXPIRES, REASON, FIELDS };
static void print_json(const char *id, char *const fields[FIELDS]) {
    fputs("{\"claim_id\":", stdout); f_print_json(id);
    fputs(",\"owner_head\":", stdout); f_print_json(fields[HEAD]); fputs(",\"path_pattern\":", stdout); f_print_json(fields[PATTERN]);
    fputs(",\"access\":", stdout); f_print_json(fields[ACCESS]); printf(",\"expires_at\":%s", number(fields[EXPIRES]) ? fields[EXPIRES] : "null");
    fputs(",\"reason\":", stdout); f_print_json(fields[REASON]); putchar('}');
}
static bool print_claim(const char *claim, const char *id, bool json, bool first) {
    static const char *const files[FIELDS] = {"owner-head", "path-pattern", "access", "expires-at", "reason"};
    char *fields[FIELDS]; bool read = true;
    for (size_t i = 0; i < FIELDS; i++) read = (fields[i] = f_record_text(claim, files[i])) && read;
    if (read && json) { if (!first) putchar(','); print_json(id, fields); }
    else if (read) printf("%s  %s  %s  %s  expires=%s  %s\n", id, fields[HEAD], fields[ACCESS], fields[PATTERN], fields[EXPIRES], fields[REASON]);
    for (size_t i = 0; i < FIELDS; i++) free(fields[i]);
    return read;
}
/* Leaves out an expired claim that is now deleted; one that cannot be deleted
 * is still shown. */
static bool current(const char *directory, const char *id, char claim[F_PATH]) {
    if (!f_record_directory(directory, id) || f_path(claim, F_PATH, directory, id)) return false;
    return !expired(claim) || (f_remove_tree(claim) && f_record_directory(directory, id));
}
static int print_claims(const char *directory, bool json) {
    struct f_names claims; char claim[F_PATH]; bool any = false; int status = f_names_load(&claims, directory, "claim_") ? 0 : 1;
    if (json) fputs("{\"schema_version\":1,\"ok\":true,\"command\":\"claim list\",\"data\":{\"claims\":[", stdout);
    for (size_t i = 0; !status && i < claims.count; i++) {
        if (!current(directory, claims.names[i], claim)) continue;
        if (print_claim(claim, claims.names[i], json, !any)) any = true; else status = 1;
    }
    if (json) puts("]}}"); else if (!any && !status) puts("No active claims");
    f_names_free(&claims);
    return status;
}
static int list(struct f_caller *by, int argc, char **argv) {
    char project[64], directory[F_PATH], claims[F_PATH];
    f_caller_json(by, &argc, argv);
    if (argc) return f_say_no(by, "invalid_input", "run hydra claim list --json", "unexpected arguments") ? 0 : 1;
    if (!f_project_directory(directory, project)) return f_say_no(by, "not_initialized", "run hydra init inside the repository", "Hydra project identity is unavailable") ? 0 : 1;
    return f_path(claims, sizeof(claims), directory, "claims") ? 1 : print_claims(claims, by->json);
}

/* --- add and remove --- */

struct claims { char project[64], directory[F_PATH], lock[96]; };
static bool claims_open(const struct f_caller *by, struct claims *claims, const char *operation) {
    char directory[F_PATH];
    if (!f_project_directory(directory, claims->project)) return f_say_no(by, "not_initialized", "run hydra init inside the repository", "Hydra project identity is unavailable");
    if (f_path(claims->directory, F_PATH, directory, "claims") || f_mkdirs(claims->directory) || f_format(claims->lock, sizeof(claims->lock), "claims_%s", claims->project)) return f_say_failed(by);
    return f_lock(claims->lock, operation) || f_say_no(by, "busy", "try again in a moment", "the claims of this project are in use");
}
static void remove_expired(const struct claims *claims) {
    struct f_names names; char claim[F_PATH];
    if (!f_names_load(&names, claims->directory, "claim_")) return;
    for (size_t i = 0; i < names.count; i++) (void)current(claims->directory, names.names[i], claim);
    f_names_free(&names);
}
struct wish { const char *pattern, *access, *reason; int64_t expires; };
static bool make(const struct claims *claims, const struct subject *subject, const struct wish *wish, char id[64]) {
    struct f_stage stage; char path[F_PATH];
    if (!f_id_new("claim_", wish->pattern, id) || f_path(path, sizeof(path), claims->directory, id)) return false;
    stage = f_stage_open(claims->directory, "claim");
    f_stage_put(&stage, "claim-id", id); f_stage_put(&stage, "owner-head", subject->head.id); f_stage_put(&stage, "path-pattern", wish->pattern);
    f_stage_put(&stage, "access", wish->access); f_stage_put(&stage, "reason", wish->reason);
    f_stage_put_time(&stage, "created-at", time(NULL)); f_stage_put_time(&stage, "expires-at", (time_t)wish->expires);
    return f_stage_publish(&stage, path);
}
static bool wish_read(const struct f_caller *by, struct wish *wish, int argc, char **argv) {
    static const char *const accesses[] = {"read", "write", NULL};
    const struct f_option options[] = {{.name = "--path", .text = &wish->pattern}, {.name = "--access", .text = &wish->access, .words = accesses}, {.name = "--reason", .text = &wish->reason},
        {.name = "--expires-at", .number = &wish->expires, .most = 999999999999}, {.name = NULL}};
    if (!f_options(by, options, argc, argv)) return false;
    if (!wish->pattern || !path_pattern(wish->pattern)) return f_say_no(by, "invalid_input", "use a repository-relative shell pattern", "--path must be a relative pattern");
    if (!wish->access) return f_say_no(by, "invalid_input", "pass --access read or --access write", "--access is required");
    if (strpbrk(wish->reason, "\t\r\n")) return f_say_no(by, "invalid_input", "write the reason on one line", "--reason must be one line without tabs");
    return wish->expires > (int64_t)time(NULL) || f_say_no(by, "invalid_input", "pass seconds since 1970, such as $(($(date +%s) + 3600))", "--expires-at must be a time in the future");
}
static int add(struct subject *subject, int argc, char **argv) {
    struct claims claims; struct wish wish = {.reason = ""}; char id[64]; bool made;
    if (!subject_words(subject, argc, argv, "run hydra claim add <head> --path <pattern> --access read|write --reason <text> --expires-at <epoch>") ||
        !wish_read(&subject->by, &wish, argc - 2, argv + 2) || !subject_load(subject, argv[1]) || !claims_open(&subject->by, &claims, "parallel claim add")) return 1;
    remove_expired(&claims);
    made = make(&claims, subject, &wish, id);
    f_unlock(claims.lock);
    if (!made) return f_say_failed(&subject->by) ? 0 : 1;
    printf("Claim %s added for %s\n", id, subject->branch);
    return 0;
}
static int take_away(const struct f_caller *by, int argc, char **argv) {
    struct claims claims; char path[F_PATH]; bool gone;
    if (argc != 1 || !f_valid_id(argv[0], "claim_")) return f_say_no(by, "not_found", "run hydra claim list", "claim could not be removed: its ID is needed") ? 0 : 1;
    if (!claims_open(by, &claims, "parallel claim remove")) return 1;
    gone = f_record_directory(claims.directory, argv[0]) && !f_path(path, sizeof(path), claims.directory, argv[0]) && !f_remove_tree(path);
    f_unlock(claims.lock);
    if (!gone) return f_say_no(by, "not_found", "run hydra claim list", "claim could not be removed") ? 0 : 1;
    printf("Claim %s removed\n", argv[0]);
    return 0;
}
int claim_command(int argc, char **argv) {
    struct subject subject = {.by = {.command = "claim", .json = f_json_requested(argc, argv)}};
    if (!argc || !strcmp(argv[0], "list")) return list(&subject.by, argc ? argc - 1 : 0, argv + (argc > 0));
    if (!strcmp(argv[0], "add")) return add(&subject, argc, argv);
    if (!strcmp(argv[0], "remove")) return take_away(&subject.by, argc - 1, argv + 1);
    return f_say_no(&subject.by, "invalid_input", "use add, list, or remove", "unknown action '%s'", argv[0]) ? 0 : 1;
}
