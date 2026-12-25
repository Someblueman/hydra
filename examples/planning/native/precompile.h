#ifndef HYDRA_EXAMPLE_PRECOMPILE_H
#define HYDRA_EXAMPLE_PRECOMPILE_H
#include "example.h"

/* Inputs are borrowed. Returned JSON/text is caller-owned (json_object_put/free).
 * The manifest owns both the parsed value and the exact bytes being admitted. */
struct manifest { json_object *value; char *raw; size_t size; };
int precompile_error(const char *message);
/* The value, and the bytes it was read from in *raw. */
json_object *precompile_read(const char *path, size_t limit, char **raw, size_t *size);
int staged_validate(const struct manifest *manifest, const char *run_id);
json_object *precompile_lower(const struct manifest *manifest, bool staged);
#endif
