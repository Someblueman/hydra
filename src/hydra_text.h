#ifndef HYDRA_TEXT_H
#define HYDRA_TEXT_H
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>

/* Text without a guessed size. Shared by hydra-tui and hydra-fleet.
 *
 * Which one to use:
 *   struct hydra_text   text put together from parts, of any length
 *   hydra_text_show     a fixed field a person reads: a cut is marked
 *   hydra_text_copy     a name, path or anything compared: whole or refused
 *
 * scripts/quality-c-calls.sh keeps the number of snprintf calls whose result
 * nobody looks at from growing. */
#if defined(__GNUC__)
#define HYDRA_MUST_USE __attribute__((warn_unused_result))
#define HYDRA_PRINTF(string, first) __attribute__((format(printf, string, first)))
#else
#define HYDRA_MUST_USE
#define HYDRA_PRINTF(string, first)
#endif

/* Starts as {0}. After a failed allocation failed stays set and later parts
 * are ignored, so one look at the end is enough. */
struct hydra_text { char *bytes; size_t length, capacity; bool failed; };

void hydra_text_add(struct hydra_text *text, const char *part);
void hydra_text_format(struct hydra_text *text, const char *format, ...) HYDRA_PRINTF(2, 3);
void hydra_text_values(struct hydra_text *text, const char *format, va_list arguments) HYDRA_PRINTF(2, 0);
/* The text, for the caller to free, and text starts over. "" when nothing was
 * added; NULL when any part was lost. */
HYDRA_MUST_USE char *hydra_text_take(struct hydra_text *text);
void hydra_text_free(struct hydra_text *text);

/* What a text that did not fit ends in. */
#define HYDRA_TEXT_CUT "... [cut]"
/* Copies value for display. False when it did not fit; out then ends in
 * HYDRA_TEXT_CUT (in dots when out is too small for that) and never in half a
 * character. */
bool hydra_text_show(char *out, size_t size, const char *value);
/* Copies all of value, or leaves out empty and returns false. */
HYDRA_MUST_USE bool hydra_text_copy(char *out, size_t size, const char *value);
#endif
