#ifndef HYDRA_FLEET_PHONE_PHONES_H
#define HYDRA_FLEET_PHONE_PHONES_H
#include "fleet/support/caller.h"

/* The phones that may use the page. In $HYDRA_HOME/phone/page/:
 *   phones/<name>/key    the SHA-256 of the secret that this phone keeps
 *   phones/<name>/since  when it was paired
 *   pairing/             code, until and tries: the one code that pairs a phone */

#define PHONE_CODE 10             /* ABCD-EFGH and its end */
#define PHONE_CODE_SECONDS 600
#define PHONE_SECRET 65

/* $HYDRA_HOME/phone/page */
HYDRA_MUST_USE bool phone_page_directory(char out[F_PATH]);
/* A new code, in place of an earlier one. */
HYDRA_MUST_USE bool phones_offer(char code[PHONE_CODE]);
/* Pairs a phone that knows the code: its name and its secret, given once. The
 * code is used up then, and after five wrong ones. */
enum phones_paired { PAIRED, PAIR_WRONG, PAIR_NONE, PAIR_FAILED };
HYDRA_MUST_USE enum phones_paired phones_pair(const char *code, const char *name, char out[F_RECORD_NAME], char secret[PHONE_SECRET]);
/* Whether a phone has this secret. */
bool phones_known(const char *name, const char *secret);
/* False when there is no such phone, or it could not be removed. */
HYDRA_MUST_USE bool phones_remove(const char *name);
/* Prints them, and returns how many there are. */
size_t phones_print(void);
#endif
