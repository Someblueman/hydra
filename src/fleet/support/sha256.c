#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "fleet/support/sha256.h"
#include "fleet/support/sha256_blocks.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* SHA-256 (FIPS 180-4), so digests need no child process. */

const uint32_t f_sha256_constants[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static uint32_t rotate(uint32_t x, unsigned n) { return (x >> n) | (x << (32U - n)); }

/* One round. The eight registers change places by name instead of moving in
 * memory: after eight rounds each is back where it was. */
#define ROUND(a, b, c, d, e, f, g, h, i) ( \
    t = (h) + (rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25)) + ((g) ^ ((e) & ((f) ^ (g)))) + f_sha256_constants[i] + w[i], \
    (d) += t, \
    (h) = t + (rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22)) + (((a) & (b)) | ((c) & ((a) | (b)))))

static void portable_block(uint32_t state[8], const unsigned char *p) {
    uint32_t w[64], a = state[0], b = state[1], c = state[2], d = state[3], e = state[4], f = state[5], g = state[6], h = state[7], t;
    unsigned i;
    for (i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | (uint32_t)p[4 * i + 3];
    for (; i < 64; i++) {
        uint32_t s0 = rotate(w[i - 15], 7) ^ rotate(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotate(w[i - 2], 17) ^ rotate(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    for (i = 0; i < 64; i += 8) {
        ROUND(a, b, c, d, e, f, g, h, i); ROUND(h, a, b, c, d, e, f, g, i + 1);
        ROUND(g, h, a, b, c, d, e, f, i + 2); ROUND(f, g, h, a, b, c, d, e, i + 3);
        ROUND(e, f, g, h, a, b, c, d, i + 4); ROUND(d, e, f, g, h, a, b, c, i + 5);
        ROUND(c, d, e, f, g, h, a, b, i + 6); ROUND(b, c, d, e, f, g, h, a, i + 7);
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

void f_sha256_portable(uint32_t state[8], const unsigned char *data, size_t blocks) {
    for (; blocks; blocks--, data += 64) portable_block(state, data);
}

static void digest_blocks(uint32_t state[8], const unsigned char *data, size_t blocks) {
    static int hardware = -1;
    if (hardware < 0) hardware = f_sha256_has_hardware();
    if (hardware) f_sha256_hardware(state, data, blocks);
    else f_sha256_portable(state, data, blocks);
}

void f_sha256_init(struct f_sha256 *s) {
    static const uint32_t initial[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s->state, initial, sizeof(initial));
    s->bytes = 0;
    s->used = 0;
}

void f_sha256_update(struct f_sha256 *s, const void *data, size_t size) {
    const unsigned char *p = data;
    size_t take;
    if (!size) return;
    s->bytes += size;
    if (s->used) {
        take = sizeof(s->buffer) - s->used < size ? sizeof(s->buffer) - s->used : size;
        memcpy(s->buffer + s->used, p, take);
        s->used += take; p += take; size -= take;
        if (s->used < sizeof(s->buffer)) return;
        digest_blocks(s->state, s->buffer, 1);
    }
    /* Whole blocks need no copy. */
    digest_blocks(s->state, p, size / sizeof(s->buffer));
    s->used = size % sizeof(s->buffer);
    memcpy(s->buffer, p + size - s->used, s->used);
}

void f_sha256_final(struct f_sha256 *s, char digest[65]) {
    static const unsigned char padding[64] = {0x80};
    uint64_t bits = s->bytes * 8U;
    unsigned char length[8];
    for (unsigned i = 0; i < 8; i++) length[i] = (unsigned char)(bits >> (56 - 8 * i));
    /* Up to 56 bytes into a block, which leaves room for the length. */
    f_sha256_update(s, padding, s->used < 56 ? 56 - s->used : 120 - s->used);
    f_sha256_update(s, length, 8);
    for (unsigned i = 0; i < 8; i++) (void)snprintf(digest + 8 * i, 9, "%08lx", (unsigned long)s->state[i]);
}

void f_sha256_text(const void *data, size_t size, char digest[65]) {
    struct f_sha256 s;
    f_sha256_init(&s);
    f_sha256_update(&s, data, size);
    f_sha256_final(&s, digest);
}

/* Digests everything fd reads to its end and closes it; -1 on a read error. */
static int hash_descriptor(int fd, char digest[65]) {
    unsigned char buffer[65536];
    struct f_sha256 s;
    ssize_t n;
    f_sha256_init(&s);
    while ((n = read(fd, buffer, sizeof(buffer))) != 0) {
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { close(fd); return -1; }
        f_sha256_update(&s, buffer, (size_t)n);
    }
    close(fd);
    f_sha256_final(&s, digest);
    return 0;
}

int f_sha256_file(const char *path, char digest[65]) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    return fd < 0 ? -1 : hash_descriptor(fd, digest);
}

int f_sha256_path(const char *path, char digest[65]) {
    struct stat st;
    /* Non-blocking only so that opening a FIFO cannot wait for a writer. */
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return -1;
    if (fstat(fd, &st) || !(S_ISREG(st.st_mode) || S_ISCHR(st.st_mode)) ||
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK)) {
        close(fd);
        return -1;
    }
    return hash_descriptor(fd, digest);
}
