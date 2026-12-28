#include "fleet/claims/claims.h"
#include "fleet/state/heads.h"
#include "fleet/state/records.h"
#include "fleet/support/answer.h"
#include "fleet/support/files.h"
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
int claim_list_command(int argc, char **argv) {
    char project[64], directory[F_PATH], claims[F_PATH]; bool json = argc == 1 && !strcmp(argv[0], "--json");
    if (argc > json) return f_refuse(f_json_requested(argc, argv), "claim", "invalid_input", "unexpected arguments", "run hydra claim list --json");
    if (!f_project_directory(directory, project) || f_path(claims, sizeof(claims), directory, "claims")) return 1;
    return print_claims(claims, json);
}
