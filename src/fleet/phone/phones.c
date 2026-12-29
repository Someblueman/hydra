#include "fleet/phone/phones.h"
#include "fleet/state/locks.h"
#include "fleet/state/records.h"
#include "fleet/support/files.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define TRIES 5
#define LETTERS "ABCDEFGHJKLMNPQRSTUVWXYZ23456789" /* 32 that nobody mixes up */

static bool random_bytes(unsigned char *out, size_t size) {
    FILE *random = fopen("/dev/urandom", "rb"); bool done;
    if (!random) return false;
    done = fread(out, 1, size, random) == size;
    (void)fclose(random);
    return done;
}
bool phone_page_directory(char out[F_PATH]) { return !f_format(out, F_PATH, "%s/phone/page", f_home); }
static bool at(const char *name, char out[F_PATH]) { return !f_format(out, F_PATH, "%s/phone/page/%s", f_home, name); }
static bool phone_at(const char *name, char out[F_PATH]) { return f_record_name(name) && !f_format(out, F_PATH, "%s/phone/page/phones/%s", f_home, name); }

/* Two phones, or a phone and a new code, may come at once. */
static bool lock(char path[F_PATH]) { return at("pairing.lock", path) && f_lock_at(path, "pair a phone", 100); }
static bool drop_code(const char *directory) { return f_present(directory) == F_MISSING || !f_remove_tree(directory); }

bool phones_offer(char code[PHONE_CODE]) {
    char directory[F_PATH], page[F_PATH], held[F_PATH]; unsigned char bytes[8]; bool done;
    if (!phone_page_directory(page) || !at("pairing", directory) || f_mkdirs(page) || !random_bytes(bytes, sizeof(bytes)) || !lock(held)) return false;
    for (size_t i = 0, n = 0; i < sizeof(bytes); i++) { if (i == 4) code[n++] = '-'; code[n++] = LETTERS[bytes[i] % 32]; code[n] = '\0'; }
    done = drop_code(directory) && !f_mkdirs(directory) && f_record_put(directory, "code", code) && f_record_put_number(directory, "until", (int64_t)time(NULL) + PHONE_CODE_SECONDS);
    f_unlock_at(held);
    return done;
}
/* As long for a wrong text as for the right one. */
static bool same(const char *a, const char *b) {
    size_t length = strlen(a); unsigned char difference = 0;
    if (length != strlen(b)) return false;
    for (size_t i = 0; i < length; i++) difference |= (unsigned char)(a[i] ^ b[i]);
    return !difference;
}
/* As it was printed, whatever case and dashes the user typed. */
static void plain_code(const char *typed, char out[PHONE_CODE]) {
    size_t n = 0;
    for (; *typed && n < PHONE_CODE - 1; typed++) {
        char letter = *typed >= 'a' && *typed <= 'z' ? (char)(*typed - 'a' + 'A') : *typed;
        if (!strchr(LETTERS, letter)) continue;
        if (n == 4) out[n++] = '-';
        out[n++] = letter;
    }
    out[n] = '\0';
}
static enum phones_paired use_code(const char *typed) {
    char directory[F_PATH], code[PHONE_CODE], given[PHONE_CODE]; int64_t tries;
    if (!at("pairing", directory)) return PAIR_FAILED;
    f_record_copy(directory, "code", code, sizeof(code)); plain_code(typed, given);
    if (!*code || f_record_number(directory, "until") <= (int64_t)time(NULL)) return PAIR_NONE;
    if (same(code, given)) return drop_code(directory) ? PAIRED : PAIR_FAILED;
    tries = f_record_number(directory, "tries") + 1;
    if (tries >= TRIES) return drop_code(directory) ? PAIR_NONE : PAIR_FAILED;
    return f_record_put_number(directory, "tries", tries) ? PAIR_WRONG : PAIR_FAILED;
}
/* The name, or the name and a number when another phone has it. */
static bool free_name(const char *name, char out[F_RECORD_NAME], char directory[F_PATH]) {
    for (int i = 1; i < 100; i++) {
        if (i == 1 && f_copy(out, F_RECORD_NAME, name)) return false;
        if (i > 1 && f_format(out, F_RECORD_NAME, "%s-%d", name, i)) return false;
        if (!phone_at(out, directory)) return false;
        if (f_present(directory) == F_MISSING) return true;
    }
    return false;
}
static bool add_phone(const char *name, char out[F_RECORD_NAME], char secret[PHONE_SECRET]) {
    char directory[F_PATH], digest[65]; unsigned char bytes[32];
    if (!random_bytes(bytes, sizeof(bytes)) || !free_name(name, out, directory)) return false;
    for (size_t i = 0; i < sizeof(bytes); i++) if (f_format(secret + 2 * i, 3, "%02x", bytes[i])) return false;
    f_sha256_text(secret, strlen(secret), digest);
    return !f_mkdirs(directory) && f_record_put_number(directory, "since", (int64_t)time(NULL)) && f_record_put(directory, "key", digest);
}
enum phones_paired phones_pair(const char *code, const char *name, char out[F_RECORD_NAME], char secret[PHONE_SECRET]) {
    char held[F_PATH]; enum phones_paired result;
    if (!lock(held)) return PAIR_FAILED;
    result = use_code(code);
    if (result == PAIRED && !add_phone(f_record_name(name) ? name : "phone", out, secret)) result = PAIR_FAILED;
    f_unlock_at(held);
    return result;
}
bool phones_known(const char *name, const char *secret) {
    char directory[F_PATH], key[65], digest[65];
    if (!phone_at(name, directory)) return false;
    f_record_copy(directory, "key", key, sizeof(key));
    f_sha256_text(secret, strlen(secret), digest);
    return same(key, digest);
}
bool phones_remove(const char *name) {
    char directory[F_PATH];
    return phone_at(name, directory) && f_present(directory) == F_FOUND && !f_remove_tree(directory);
}
size_t phones_print(void) {
    char directory[F_PATH], phone[F_PATH], day[32]; struct f_names names; size_t count;
    if (!at("phones", directory) || !f_names_load(&names, directory, "")) return 0;
    for (size_t i = 0; i < names.count; i++) {
        time_t since; struct tm when;
        if (!phone_at(names.names[i], phone)) continue;
        since = (time_t)f_record_number(phone, "since");
        if (!localtime_r(&since, &when) || !strftime(day, sizeof(day), "%Y-%m-%d", &when)) *day = '\0';
        printf("%s  %s, paired %s\n", i ? "       " : "Phones:", names.names[i], day);
    }
    count = names.count;
    f_names_free(&names);
    return count;
}
