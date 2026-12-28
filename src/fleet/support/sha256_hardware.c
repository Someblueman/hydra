#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "fleet/support/sha256_blocks.h"

/* SHA-256 with the processor's own instructions, about four times as fast as
 * the portable code: the SHA extensions of x86-64 and those of 64-bit ARM. The
 * functions are compiled for processors that have them whatever the build is
 * for, and f_sha256_has_hardware asks at run time. Every other compiler and
 * processor uses the portable code, and so does an older clang whose build is not
 * for ARM processors with these instructions: its arm_neon.h then hides them. */

#if defined(__x86_64__) && defined(__GNUC__)
#include <cpuid.h>
#include <immintrin.h>

bool f_sha256_has_hardware(void) {
    unsigned a, b, c, d;
    if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & (1U << 9)) || !(c & (1U << 19))) return false; /* SSSE3, SSE4.1 */
    if (__get_cpuid_max(0, NULL) < 7) return false;
    __cpuid_count(7, 0, a, b, c, d);
    return (b & (1U << 29)) != 0; /* SHA */
}

static __m128i load(const void *from) { return _mm_loadu_si128((const __m128i *)from); }

__attribute__((target("sha,sse4.1,ssse3")))
void f_sha256_hardware(uint32_t state[8], const unsigned char *data, size_t blocks) {
    const __m128i order = _mm_set_epi64x(0x0c0d0e0f08090a0bLL, 0x0405060700010203LL);
    /* The instructions want the state as ABEF and CDGH. */
    __m128i badc = _mm_shuffle_epi32(load(&state[0]), 0xB1), hgfe = _mm_shuffle_epi32(load(&state[4]), 0x1B);
    __m128i abef = _mm_alignr_epi8(badc, hgfe, 8), cdgh = _mm_blend_epi16(hgfe, badc, 0xF0);
    for (; blocks; blocks--, data += 64) {
        const __m128i before_abef = abef, before_cdgh = cdgh;
        __m128i w[4];
        unsigned i;
        for (i = 0; i < 4; i++) w[i] = _mm_shuffle_epi8(load(data + 16 * i), order);
        for (i = 0; i < 16; i++) {
            __m128i *now = &w[i & 3], sum;
            if (i >= 4) {
                __m128i seventh = _mm_alignr_epi8(w[(i + 3) & 3], w[(i + 2) & 3], 4);
                *now = _mm_sha256msg2_epu32(_mm_add_epi32(_mm_sha256msg1_epu32(*now, w[(i + 1) & 3]), seventh), w[(i + 3) & 3]);
            }
            sum = _mm_add_epi32(*now, load(&f_sha256_constants[4 * i]));
            cdgh = _mm_sha256rnds2_epu32(cdgh, abef, sum);
            abef = _mm_sha256rnds2_epu32(abef, cdgh, _mm_shuffle_epi32(sum, 0x0E));
        }
        abef = _mm_add_epi32(abef, before_abef);
        cdgh = _mm_add_epi32(cdgh, before_cdgh);
    }
    badc = _mm_shuffle_epi32(abef, 0x1B); hgfe = _mm_shuffle_epi32(cdgh, 0xB1);
    _mm_storeu_si128((__m128i *)(void *)&state[0], _mm_blend_epi16(badc, hgfe, 0xF0));
    _mm_storeu_si128((__m128i *)(void *)&state[4], _mm_alignr_epi8(hgfe, badc, 8));
}

#elif defined(__aarch64__) && defined(__GNUC__) && (defined(__APPLE__) || defined(__linux__)) && \
    (!defined(__clang__) || defined(__ARM_FEATURE_SHA2) || __clang_major__ >= 16)
#include <arm_neon.h>
#ifdef __APPLE__
#include <sys/types.h>
#include <sys/sysctl.h>

/* Unknown before macOS 12, which then uses the portable code. */
bool f_sha256_has_hardware(void) {
    int present = 0;
    size_t size = sizeof(present);
    return !sysctlbyname("hw.optional.arm.FEAT_SHA256", &present, &size, NULL, 0) && present;
}
#else
#include <sys/auxv.h>

#define ARM64_HWCAP_SHA2 (1UL << 6)
bool f_sha256_has_hardware(void) { return (getauxval(AT_HWCAP) & ARM64_HWCAP_SHA2) != 0; }
#endif

#ifdef __clang__
__attribute__((target("sha2")))
#else
__attribute__((target("+crypto")))
#endif
void f_sha256_hardware(uint32_t state[8], const unsigned char *data, size_t blocks) {
    uint32x4_t abcd = vld1q_u32(&state[0]), efgh = vld1q_u32(&state[4]);
    for (; blocks; blocks--, data += 64) {
        const uint32x4_t before_abcd = abcd, before_efgh = efgh;
        uint32x4_t w[4];
        unsigned i;
        for (i = 0; i < 4; i++) w[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 16 * i)));
        for (i = 0; i < 16; i++) {
            uint32x4_t *now = &w[i & 3], sum, last = abcd;
            if (i >= 4) *now = vsha256su1q_u32(vsha256su0q_u32(*now, w[(i + 1) & 3]), w[(i + 2) & 3], w[(i + 3) & 3]);
            sum = vaddq_u32(*now, vld1q_u32(&f_sha256_constants[4 * i]));
            abcd = vsha256hq_u32(abcd, efgh, sum);
            efgh = vsha256h2q_u32(efgh, last, sum);
        }
        abcd = vaddq_u32(abcd, before_abcd);
        efgh = vaddq_u32(efgh, before_efgh);
    }
    vst1q_u32(&state[0], abcd); vst1q_u32(&state[4], efgh);
}

#else
bool f_sha256_has_hardware(void) { return false; }
void f_sha256_hardware(uint32_t state[8], const unsigned char *data, size_t blocks) { f_sha256_portable(state, data, blocks); }
#endif
