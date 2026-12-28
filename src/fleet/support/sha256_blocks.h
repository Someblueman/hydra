#ifndef HYDRA_FLEET_SUPPORT_SHA256_BLOCKS_H
#define HYDRA_FLEET_SUPPORT_SHA256_BLOCKS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The block functions behind sha256.h: whole 64-byte blocks into the state.
 * Both give the same state. The hardware one may be called only when
 * f_sha256_has_hardware says that this processor has the instructions. */
extern const uint32_t f_sha256_constants[64];
void f_sha256_portable(uint32_t state[8], const unsigned char *data, size_t blocks);
bool f_sha256_has_hardware(void);
void f_sha256_hardware(uint32_t state[8], const unsigned char *data, size_t blocks);
#endif
