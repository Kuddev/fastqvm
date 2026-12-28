/* SPDX-License-Identifier: Apache-2.0 */
#ifndef SINAPIS_PIXELS_H
#define SINAPIS_PIXELS_H

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#if !defined(SINAPIS_SCALAR) && defined(__AVX2__)
#include <immintrin.h>
#elif !defined(SINAPIS_SCALAR) && defined(__SSE2__)
#include <emmintrin.h>
#elif !defined(SINAPIS_SCALAR) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif

/* Masks are nonzero at each call site. */
static inline unsigned sinapis_ctz32(uint32_t value)
{
    return __builtin_ctz(value);
}

static inline unsigned sinapis_clz32(uint32_t value)
{
    return __builtin_clz(value);
}

static inline uint32_t load_pixel(const uint8_t *src)
{
    uint32_t v;
    memcpy(&v, src, sizeof(v));
    return v;
}

static inline void opaque_row(uint8_t *dst, const uint8_t *src, unsigned width)
{
    unsigned x = 0;
#if !defined(SINAPIS_SCALAR) && defined(__AVX2__)
    const __m256i mask = _mm256_set1_epi32(0xff000000u);
    for (; x + 8 <= width; x += 8) {
        __m256i v = _mm256_loadu_si256((const __m256i *)(src + 4 * x));
        _mm256_storeu_si256((__m256i *)(dst + 4 * x), _mm256_or_si256(v, mask));
    }
#elif !defined(SINAPIS_SCALAR) && defined(__SSE2__)
    const __m128i mask = _mm_set1_epi32(0xff000000u);
    for (; x + 4 <= width; x += 4) {
        __m128i v = _mm_loadu_si128((const __m128i *)(src + 4 * x));
        _mm_storeu_si128((__m128i *)(dst + 4 * x), _mm_or_si128(v, mask));
    }
#elif !defined(SINAPIS_SCALAR) && defined(__ARM_NEON)
    const uint8x16_t mask = vreinterpretq_u8_u32(vdupq_n_u32(0xff000000u));
    for (; x + 4 <= width; x += 4) {
        vst1q_u8(dst + 4 * x, vorrq_u8(vld1q_u8(src + 4 * x), mask));
    }
#endif
    for (; x < width; x++) {
        uint32_t v = load_pixel(src + 4 * x) | 0xff000000u;
        memcpy(dst + 4 * x, &v, 4);
    }
}

/* One bit per differing byte (or the low bit of each differing pixel). */
static inline void direct_expand_diff(unsigned x, uint32_t diff,
                                      unsigned *left, unsigned *right)
{
    if (diff) {
        unsigned l = x + (sinapis_ctz32(diff) >> 2);
        unsigned r = x + ((31u - sinapis_clz32(diff)) >> 2) + 1;
        if (l < *left) {
            *left = l;
        }
        if (r > *right) {
            *right = r;
        }
    }
}

/* Normalize a leased BGRA row in place. Compare the normalized values with
 * the opaque publication, if needed, without reading the row a second time. */
static inline void normalize_direct_row(uint8_t *row, const uint8_t *last,
                                        unsigned width, unsigned *left,
                                        unsigned *right)
{
    unsigned x = 0;
#if !defined(SINAPIS_SCALAR) && defined(__AVX2__)
    const __m256i alpha = _mm256_set1_epi32((int)0xff000000u);
    for (; x + 8 <= width; x += 8) {
        __m256i v = _mm256_loadu_si256((const __m256i *)(row + 4 * x));
        __m256i opaque = _mm256_or_si256(v, alpha);
        if (!_mm256_testc_si256(v, alpha)) {
            _mm256_storeu_si256((__m256i *)(row + 4 * x), opaque);
        }
        if (last) {
            __m256i prev = _mm256_loadu_si256((const __m256i *)(last + 4 * x));
            __m256i eq = _mm256_cmpeq_epi32(opaque, prev);
            direct_expand_diff(x, ~(uint32_t)_mm256_movemask_epi8(eq), left, right);
        }
    }
#elif !defined(SINAPIS_SCALAR) && defined(__SSE2__)
    const __m128i alpha = _mm_set1_epi32((int)0xff000000u);
    /* One alpha check and one damage mask per 64 bytes. Fold the four
     * comparisons to one bit per pixel before locating either edge. */
    for (; x + 16 <= width; x += 16) {
        uint8_t *p = row + 4 * x;
        __m128i a = _mm_loadu_si128((const __m128i *)p);
        __m128i b = _mm_loadu_si128((const __m128i *)(p + 16));
        __m128i c = _mm_loadu_si128((const __m128i *)(p + 32));
        __m128i d = _mm_loadu_si128((const __m128i *)(p + 48));
        __m128i all = _mm_and_si128(_mm_and_si128(a, b), _mm_and_si128(c, d));
        if ((_mm_movemask_epi8(_mm_cmpeq_epi8(all, alpha)) & 0x8888) != 0x8888) {
            a = _mm_or_si128(a, alpha);
            b = _mm_or_si128(b, alpha);
            c = _mm_or_si128(c, alpha);
            d = _mm_or_si128(d, alpha);
            _mm_storeu_si128((__m128i *)p, a);
            _mm_storeu_si128((__m128i *)(p + 16), b);
            _mm_storeu_si128((__m128i *)(p + 32), c);
            _mm_storeu_si128((__m128i *)(p + 48), d);
        }
        if (last) {
            const uint8_t *q = last + 4 * x;
            a = _mm_cmpeq_epi32(a, _mm_loadu_si128((const __m128i *)q));
            b = _mm_cmpeq_epi32(b, _mm_loadu_si128((const __m128i *)(q + 16)));
            c = _mm_cmpeq_epi32(c, _mm_loadu_si128((const __m128i *)(q + 32)));
            d = _mm_cmpeq_epi32(d, _mm_loadu_si128((const __m128i *)(q + 48)));
            __m128i eq = _mm_packs_epi16(_mm_packs_epi32(a, b), _mm_packs_epi32(c, d));
            uint32_t diff = 0xffffu ^ _mm_movemask_epi8(eq);
            if (diff) {
                unsigned l = x + sinapis_ctz32(diff);
                unsigned r = x + 32u - sinapis_clz32(diff);
                *left = l < *left ? l : *left;
                *right = r > *right ? r : *right;
            }
        }
    }
    for (; x + 4 <= width; x += 4) {
        __m128i v = _mm_loadu_si128((const __m128i *)(row + 4 * x));
        __m128i opaque = _mm_or_si128(v, alpha);
        if (_mm_movemask_epi8(_mm_cmpeq_epi32(v, opaque)) != 0xffff) {
            _mm_storeu_si128((__m128i *)(row + 4 * x), opaque);
        }
        if (last) {
            __m128i prev = _mm_loadu_si128((const __m128i *)(last + 4 * x));
            __m128i eq = _mm_cmpeq_epi32(opaque, prev);
            direct_expand_diff(x, 0xffffu ^ _mm_movemask_epi8(eq), left, right);
        }
    }
#elif !defined(SINAPIS_SCALAR) && defined(__aarch64__) && defined(__ARM_NEON)
    const uint32x4_t alpha = vdupq_n_u32(0xff000000u);
    const uint32x4_t bits = { 1, 16, 256, 4096 };
    for (; x + 4 <= width; x += 4) {
        uint32x4_t v = vreinterpretq_u32_u8(vld1q_u8(row + 4 * x));
        uint32x4_t opaque = vorrq_u32(v, alpha);
        if (vminvq_u32(v) < 0xff000000u) {
            vst1q_u8(row + 4 * x, vreinterpretq_u8_u32(opaque));
        }
        if (last) {
            uint32x4_t prev = vreinterpretq_u32_u8(vld1q_u8(last + 4 * x));
            uint32x4_t eq = vceqq_u32(opaque, prev);
            direct_expand_diff(x, vaddvq_u32(vbicq_u32(bits, eq)), left, right);
        }
    }
#endif
    for (; x < width; x++) {
        uint8_t *p = row + 4 * x;
        if (p[3] != 255) {
            p[3] = 255;
        }
        if (last && load_pixel(p) != load_pixel(last + 4 * x)) {
            if (x < *left) {
                *left = x;
            }
            if (x + 1 > *right) {
                *right = x + 1;
            }
        }
    }
}

/* Sum B, R and G in separate 16-bit lanes. Sixteen samples and the
 * rounding bias fit each lane, even for white pixels. */
static inline uint64_t channels(const uint8_t *p)
{
    uint32_t v = load_pixel(p);
    return (v & 0xff00ffu) | ((uint64_t)(v & 0xff00u) << 24);
}

static inline uint64_t four_pixels(const uint8_t *p)
{
    return channels(p) + channels(p + 4) + channels(p + 8) + channels(p + 12);
}

static inline void store_average(uint8_t *dst, uint64_t avg)
{
    uint32_t v = 0xff000000u | (avg & 0xff00ffu) | ((avg >> 24) & 0xff00u);
    memcpy(dst, &v, 4);
}

#if !defined(SINAPIS_SCALAR) && defined(__SSE2__)
/* Widen before adding: averaging each axis separately would round twice.
 * Each 64-bit half holds four 16-bit channel sums for a single output. */
static inline __m128i sum_two_boxes(const uint8_t *row, size_t stride)
{
    const __m128i zero = _mm_setzero_si128();
    __m128i a = _mm_loadu_si128((const __m128i *)row);
    __m128i b = _mm_loadu_si128((const __m128i *)(row + stride));
    __m128i lo = _mm_add_epi16(_mm_unpacklo_epi8(a, zero),
                               _mm_unpacklo_epi8(b, zero));
    __m128i hi = _mm_add_epi16(_mm_unpackhi_epi8(a, zero),
                               _mm_unpackhi_epi8(b, zero));
    return _mm_add_epi16(_mm_unpacklo_epi64(lo, hi), _mm_unpackhi_epi64(lo, hi));
}

static inline __m128i sum_box4_pairs(const uint8_t *row, size_t stride)
{
    /* Keep the even and odd columns separate until two boxes are ready. */
    const __m128i zero = _mm_setzero_si128();
    __m128i sum = zero;
    for (unsigned j = 0; j < 4; j++) {
        __m128i v = _mm_loadu_si128((const __m128i *)(row + j * stride));
        sum = _mm_add_epi16(sum, _mm_add_epi16(_mm_unpacklo_epi8(v, zero),
                                               _mm_unpackhi_epi8(v, zero)));
    }
    return sum;
}
#elif !defined(SINAPIS_SCALAR) && defined(__aarch64__) && defined(__ARM_NEON)
/* Each 64-bit lane holds one widened BGRA pixel. Round only after both
 * dimensions have been summed, including for alternating odd samples. */
static inline uint16x8_t sum_two_boxes(const uint8_t *row, size_t stride)
{
    uint8x16_t a = vld1q_u8(row);
    uint8x16_t b = vld1q_u8(row + stride);
    uint64x2_t lo = vreinterpretq_u64_u16(vaddl_u8(vget_low_u8(a), vget_low_u8(b)));
    uint64x2_t hi = vreinterpretq_u64_u16(vaddl_high_u8(a, b));
    return vaddq_u16(vreinterpretq_u16_u64(vuzp1q_u64(lo, hi)),
                     vreinterpretq_u16_u64(vuzp2q_u64(lo, hi)));
}

static inline uint16x4_t sum_box4(const uint8_t *row, size_t stride)
{
    uint8x16_t a = vld1q_u8(row);
    uint8x16_t b = vld1q_u8(row + stride);
    uint8x16_t c = vld1q_u8(row + 2 * stride);
    uint8x16_t d = vld1q_u8(row + 3 * stride);
    uint16x8_t ab = vaddl_u8(vget_low_u8(a), vget_low_u8(b));
    uint16x8_t cd = vaddl_u8(vget_low_u8(c), vget_low_u8(d));
    ab = vaddw_high_u8(vaddw_high_u8(ab, a), b);
    cd = vaddw_high_u8(vaddw_high_u8(cd, c), d);
    uint16x8_t pairs = vaddq_u16(ab, cd);
    return vadd_u16(vget_low_u16(pairs), vget_high_u16(pairs));
}
#endif

static inline void box_row(uint8_t *dst, const uint8_t *row, size_t stride,
                           unsigned width, unsigned ny, unsigned scale)
{
    unsigned x = 0;
    if (scale == 2 && ny == 2) {
#if !defined(SINAPIS_SCALAR) && defined(__SSE2__)
        const __m128i alpha = _mm_set1_epi32((int)0xff000000u);
        const __m128i bias = _mm_set1_epi16(2);
        for (; x + 8 <= width; x += 8, dst += 16, row += 32) {
            __m128i lo = sum_two_boxes(row, stride);
            __m128i hi = sum_two_boxes(row + 16, stride);
            lo = _mm_srli_epi16(_mm_add_epi16(lo, bias), 2);
            hi = _mm_srli_epi16(_mm_add_epi16(hi, bias), 2);
            __m128i avg = _mm_packus_epi16(lo, hi);
            _mm_storeu_si128((__m128i *)dst, _mm_or_si128(avg, alpha));
        }
#elif !defined(SINAPIS_SCALAR) && defined(__aarch64__) && defined(__ARM_NEON)
        const uint8x16_t alpha = vreinterpretq_u8_u32(vdupq_n_u32(0xff000000u));
        for (; x + 8 <= width; x += 8, dst += 16, row += 32) {
            uint16x8_t lo = sum_two_boxes(row, stride);
            uint16x8_t hi = sum_two_boxes(row + 16, stride);
            uint8x16_t avg = vrshrn_high_n_u16(vrshrn_n_u16(lo, 2), hi, 2);
            vst1q_u8(dst, vorrq_u8(avg, alpha));
        }
#endif
        for (; x + 2 <= width; x += 2, dst += 4, row += 8) {
            uint64_t sum = channels(row) + channels(row + 4) +
                           channels(row + stride) + channels(row + stride + 4);
            store_average(dst, (sum + UINT64_C(0x200020002)) >> 2);
        }
    } else if (scale == 4 && ny == 4) {
#if !defined(SINAPIS_SCALAR) && defined(__SSE2__)
        const __m128i alpha = _mm_set1_epi32((int)0xff000000u);
        const __m128i bias = _mm_set1_epi16(8);
        for (; x + 8 <= width; x += 8, dst += 8, row += 32) {
            __m128i a = sum_box4_pairs(row, stride);
            __m128i b = sum_box4_pairs(row + 16, stride);
            __m128i sum = _mm_add_epi16(_mm_unpacklo_epi64(a, b),
                                        _mm_unpackhi_epi64(a, b));
            __m128i avg = _mm_srli_epi16(_mm_add_epi16(sum, bias), 4);
            _mm_storel_epi64((__m128i *)dst, _mm_or_si128(_mm_packus_epi16(avg, avg), alpha));
        }
#elif !defined(SINAPIS_SCALAR) && defined(__aarch64__) && defined(__ARM_NEON)
        const uint8x8_t alpha = vreinterpret_u8_u32(vdup_n_u32(0xff000000u));
        for (; x + 8 <= width; x += 8, dst += 8, row += 32) {
            uint16x8_t sum = vcombine_u16(sum_box4(row, stride), sum_box4(row + 16, stride));
            vst1_u8(dst, vorr_u8(vrshrn_n_u16(sum, 4), alpha));
        }
#endif
        for (; x + 4 <= width; x += 4, dst += 4, row += 16) {
            uint64_t sum = four_pixels(row) + four_pixels(row + stride) +
                           four_pixels(row + stride * 2) + four_pixels(row + stride * 3);
            store_average(dst, (sum + UINT64_C(0x800080008)) >> 4);
        }
    }
    /* For a clipped edge, round first and multiply by ceil(65536 / n).
     * The numerator is at most 4088, so the upward error is < 1/16,
     * smaller than the gap between adjacent fractions for every n <= 16. */
    static const unsigned reciprocal[] = {
        0, 65536, 32768, 21846, 16384, 13108, 10923, 9363, 8192,
        7282, 6554, 5958, 5462, 5042, 4682, 4370, 4096,
    };
    for (; x < width; x += scale, dst += 4) {
        unsigned nx = width - x < scale ? width - x : scale;
        unsigned n = nx * ny;
        for (unsigned c = 0; c < 3; c++) {
            unsigned sum = 0;
            for (unsigned j = 0; j < ny; j++) {
                for (unsigned i = 0; i < nx; i++) {
                    sum += row[j * stride + i * 4 + c];
                }
            }
            dst[c] = ((sum + n / 2) * reciprocal[n]) >> 16;
        }
        dst[3] = 255;
        row += nx * 4;
    }
}

static inline bool same_rgb(const uint8_t *src, const uint8_t *last, unsigned width)
{
    unsigned x = 0;
#if !defined(SINAPIS_SCALAR) && defined(__AVX2__)
    const __m256i rgb = _mm256_set1_epi32(0xffffffu);
    for (; x + 8 <= width; x += 8) {
        __m256i a = _mm256_loadu_si256((const __m256i *)(src + 4 * x));
        __m256i b = _mm256_loadu_si256((const __m256i *)(last + 4 * x));
        if (!_mm256_testz_si256(_mm256_xor_si256(a, b), rgb)) {
            return false;
        }
    }
#elif !defined(SINAPIS_SCALAR) && defined(__SSE2__)
    /* Frequently changing rows can exit without a full cache-line load. */
    if (width && ((load_pixel(src) ^ load_pixel(last)) & 0xffffffu)) {
        return false;
    }
    /* Reduce four vectors to one RGB mask; alpha lanes never participate. */
    for (; x + 16 <= width; x += 16) {
        const uint8_t *a = src + 4 * x, *b = last + 4 * x;
        __m128i m0 = _mm_cmpeq_epi8(_mm_loadu_si128((const __m128i *)a),
                                     _mm_loadu_si128((const __m128i *)b));
        __m128i m1 = _mm_cmpeq_epi8(_mm_loadu_si128((const __m128i *)(a + 16)),
                                     _mm_loadu_si128((const __m128i *)(b + 16)));
        __m128i m2 = _mm_cmpeq_epi8(_mm_loadu_si128((const __m128i *)(a + 32)),
                                     _mm_loadu_si128((const __m128i *)(b + 32)));
        __m128i m3 = _mm_cmpeq_epi8(_mm_loadu_si128((const __m128i *)(a + 48)),
                                     _mm_loadu_si128((const __m128i *)(b + 48)));
        __m128i equal = _mm_and_si128(_mm_and_si128(m0, m1), _mm_and_si128(m2, m3));
        if ((_mm_movemask_epi8(equal) & 0x7777) != 0x7777) {
            return false;
        }
    }
    for (; x + 4 <= width; x += 4) {
        __m128i a = _mm_loadu_si128((const __m128i *)(src + 4 * x));
        __m128i b = _mm_loadu_si128((const __m128i *)(last + 4 * x));
        if ((_mm_movemask_epi8(_mm_cmpeq_epi8(a, b)) & 0x7777) != 0x7777) {
            return false;
        }
    }
#elif !defined(SINAPIS_SCALAR) && defined(__aarch64__) && defined(__ARM_NEON)
    /* Reduce once per cache line. OR preserves channel positions, so alpha
     * differences still cannot make a static frame dirty. */
    for (; x + 16 <= width; x += 16) {
        const uint8_t *a = src + x * 4, *b = last + x * 4;
        uint8x16_t d0 = veorq_u8(vld1q_u8(a), vld1q_u8(b));
        uint8x16_t d1 = veorq_u8(vld1q_u8(a + 16), vld1q_u8(b + 16));
        uint8x16_t d2 = veorq_u8(vld1q_u8(a + 32), vld1q_u8(b + 32));
        uint8x16_t d3 = veorq_u8(vld1q_u8(a + 48), vld1q_u8(b + 48));
        uint8x16_t diff = vorrq_u8(vorrq_u8(d0, d1), vorrq_u8(d2, d3));
        if (vmaxvq_u32(vandq_u32(vreinterpretq_u32_u8(diff), vdupq_n_u32(0xffffffu)))) {
            return false;
        }
    }
    for (; x + 4 <= width; x += 4) {
        uint8x16_t different = veorq_u8(vld1q_u8(src + 4 * x), vld1q_u8(last + 4 * x));
        if (vmaxvq_u32(vandq_u32(vreinterpretq_u32_u8(different), vdupq_n_u32(0xffffffu)))) {
            return false;
        }
    }
#endif
    for (; x < width; x++) {
        if ((load_pixel(src + x * 4) ^ load_pixel(last + x * 4)) & 0xffffffu) {
            return false;
        }
    }
    return true;
}

/* Return first pixel index in [0, limit) where 32-bit pixels differ, or limit. */
static inline unsigned find_first_diff_px(const uint8_t *a, const uint8_t *b,
                                          unsigned limit)
{
    unsigned x = 0;
#if !defined(SINAPIS_SCALAR) && defined(__AVX2__)
    for (; x + 8 <= limit; x += 8) {
        __m256i va = _mm256_loadu_si256((const __m256i *)(a + (size_t)4 * x));
        __m256i vb = _mm256_loadu_si256((const __m256i *)(b + (size_t)4 * x));
        uint32_t eq = (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi32(va, vb));
        if (eq != 0xffffffffu) {
            return x + (sinapis_ctz32(~eq) >> 2);
        }
    }
#elif !defined(SINAPIS_SCALAR) && defined(__SSE2__)
    for (; x + 4 <= limit; x += 4) {
        __m128i va = _mm_loadu_si128((const __m128i *)(a + (size_t)4 * x));
        __m128i vb = _mm_loadu_si128((const __m128i *)(b + (size_t)4 * x));
        uint32_t eq = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi32(va, vb));
        if (eq != 0xffffu) {
            return x + (sinapis_ctz32((~eq) & 0xffffu) >> 2);
        }
    }
#endif
    while (x < limit && load_pixel(a + (size_t)4 * x) == load_pixel(b + (size_t)4 * x)) {
        x++;
    }
    return x;
}

/* Return one past the last pixel index in [right, width) where 32-bit pixels differ,
 * or right if all pixels in [right, width) match. */
static inline unsigned find_last_diff_px(const uint8_t *a, const uint8_t *b,
                                         unsigned right, unsigned width)
{
    unsigned x = width;
#if !defined(SINAPIS_SCALAR) && defined(__AVX2__)
    while (x >= right + 8) {
        x -= 8;
        __m256i va = _mm256_loadu_si256((const __m256i *)(a + (size_t)4 * x));
        __m256i vb = _mm256_loadu_si256((const __m256i *)(b + (size_t)4 * x));
        uint32_t eq = (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi32(va, vb));
        if (eq != 0xffffffffu) {
            return x + 8u - (sinapis_clz32(~eq) >> 2);
        }
    }
#elif !defined(SINAPIS_SCALAR) && defined(__SSE2__)
    while (x >= right + 4) {
        x -= 4;
        __m128i va = _mm_loadu_si128((const __m128i *)(a + (size_t)4 * x));
        __m128i vb = _mm_loadu_si128((const __m128i *)(b + (size_t)4 * x));
        uint32_t diff = (~(uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi32(va, vb))) & 0xffffu;
        if (diff) {
            return x + ((31u - sinapis_clz32(diff)) >> 2) + 1u;
        }
    }
#endif
    while (x > right &&
           load_pixel(a + (size_t)(x - 1) * 4) == load_pixel(b + (size_t)(x - 1) * 4)) {
        x--;
    }
    return x;
}

/* Single-pass fused RGB diff + opaque alpha write + dirty column tracking.
 * Precondition: `last` has opaque alpha (0xff in byte 3).
 * Returns false if all RGB channels in the row match `last` (dst untouched).
 * Returns true if any RGB channel differs, having written the full opaque row
 * to `dst` (skipping prefix copy when `dst_matches_last` is true) and expanded
 * [*left_io, *right_io) to cover all differing columns in this row. */
static inline bool opaque_diff_row(uint8_t *dst, const uint8_t *src,
                                   const uint8_t *last, unsigned width,
                                   bool dst_matches_last,
                                   unsigned *left_io, unsigned *right_io)
{
    unsigned x = 0;
    unsigned first_diff = width;

#if !defined(SINAPIS_SCALAR) && defined(__AVX2__)
    const __m256i alpha256 = _mm256_set1_epi32((int)0xff000000u);
    for (; x + 8 <= width; x += 8) {
        __m256i s = _mm256_loadu_si256((const __m256i *)(src + (size_t)4 * x));
        __m256i so = _mm256_or_si256(s, alpha256);
        __m256i l = _mm256_loadu_si256((const __m256i *)(last + (size_t)4 * x));
        uint32_t eq = (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi32(so, l));
        if (eq != 0xffffffffu) {
            first_diff = x + (sinapis_ctz32(~eq) >> 2);
            break;
        }
    }
#elif !defined(SINAPIS_SCALAR) && defined(__SSE2__)
    const __m128i alpha128 = _mm_set1_epi32((int)0xff000000u);
    for (; x + 4 <= width; x += 4) {
        __m128i s = _mm_loadu_si128((const __m128i *)(src + (size_t)4 * x));
        __m128i so = _mm_or_si128(s, alpha128);
        __m128i l = _mm_loadu_si128((const __m128i *)(last + (size_t)4 * x));
        uint32_t eq = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi32(so, l));
        if (eq != 0xffffu) {
            first_diff = x + (sinapis_ctz32((~eq) & 0xffffu) >> 2);
            break;
        }
    }
#endif
    if (first_diff == width) {
        for (; x < width; x++) {
            uint32_t so = load_pixel(src + (size_t)4 * x) | 0xff000000u;
            if (so != load_pixel(last + (size_t)4 * x)) {
                first_diff = x;
                break;
            }
        }
        if (first_diff == width) {
            return false;
        }
    }

    if (first_diff < *left_io) {
        *left_io = first_diff;
    }
    if (first_diff + 1 > *right_io) {
        *right_io = first_diff + 1;
    }

    if (x > 0 && !dst_matches_last) {
        memcpy(dst, last, (size_t)4 * x);
    }

    unsigned cur_right = *right_io;
    if (cur_right >= width) {
        opaque_row(dst + (size_t)4 * x, src + (size_t)4 * x, width - x);
        return true;
    }

    if (cur_right > x) {
        opaque_row(dst + (size_t)4 * x, src + (size_t)4 * x, cur_right - x);
        x = cur_right;
    }

    unsigned last_diff_end = cur_right;
#if !defined(SINAPIS_SCALAR) && defined(__AVX2__)
    unsigned last_vec_x = 0;
    uint32_t last_vec_mask = 0;
    for (; x + 8 <= width; x += 8) {
        __m256i s = _mm256_loadu_si256((const __m256i *)(src + (size_t)4 * x));
        __m256i so = _mm256_or_si256(s, alpha256);
        _mm256_storeu_si256((__m256i *)(dst + (size_t)4 * x), so);
        __m256i l = _mm256_loadu_si256((const __m256i *)(last + (size_t)4 * x));
        uint32_t diff = ~(uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi32(so, l));
        if (diff) {
            last_vec_x = x;
            last_vec_mask = diff;
        }
    }
    if (last_vec_mask) {
        last_diff_end = last_vec_x + 8u - (sinapis_clz32(last_vec_mask) >> 2);
    }
#elif !defined(SINAPIS_SCALAR) && defined(__SSE2__)
    unsigned last_vec_x = 0;
    uint32_t last_vec_mask = 0;
    for (; x + 4 <= width; x += 4) {
        __m128i s = _mm_loadu_si128((const __m128i *)(src + (size_t)4 * x));
        __m128i so = _mm_or_si128(s, alpha128);
        _mm_storeu_si128((__m128i *)(dst + (size_t)4 * x), so);
        __m128i l = _mm_loadu_si128((const __m128i *)(last + (size_t)4 * x));
        uint32_t diff = (~(uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi32(so, l))) & 0xffffu;
        if (diff) {
            last_vec_x = x;
            last_vec_mask = diff;
        }
    }
    if (last_vec_mask) {
        last_diff_end = last_vec_x + ((31u - sinapis_clz32(last_vec_mask)) >> 2) + 1u;
    }
#endif
    for (; x < width; x++) {
        uint32_t so = load_pixel(src + (size_t)4 * x) | 0xff000000u;
        memcpy(dst + (size_t)4 * x, &so, 4);
        if (so != load_pixel(last + (size_t)4 * x)) {
            last_diff_end = x + 1;
        }
    }
    if (last_diff_end > *right_io) {
        *right_io = last_diff_end;
    }
    return true;
}

/* Materialize a fallback row. A stale slot needs a write even for unchanged
 * pixels: filter into it directly. Only use scratch when a static row can
 * avoid that write. A change invalidates all other slots for this row. */
static inline bool sinapis_convert_row(uint8_t *dst, const uint8_t *src,
                                       const uint8_t *last, size_t stride,
                                       unsigned width, unsigned ny, unsigned scale,
                                       uint8_t *scratch, uint8_t bit, uint8_t *slots,
                                       unsigned *left, unsigned *right)
{
    bool matches = (*slots & bit) != 0;
    bool changed = true;
    if (scale == 1) {
        if (!last) {
            opaque_row(dst, src, width);
        } else {
            changed = opaque_diff_row(dst, src, last, width, matches, left, right);
            if (!changed && !matches) {
                memcpy(dst, last, (size_t)width * 4);
            }
        }
    } else {
        uint8_t *filtered = matches ? scratch : dst;
        unsigned n = (width + scale - 1) / scale;
        box_row(filtered, src, stride, width, ny, scale);
        if (last) {
            unsigned first = find_first_diff_px(filtered, last, n);
            changed = first != n;
            if (changed) {
                if (matches) {
                    memcpy(dst, filtered, (size_t)n * 4);
                }
                if (first < *left) {
                    *left = first;
                }
                if (first + 1 > *right) {
                    *right = first + 1;
                }
                if (*right < n) {
                    *right = find_last_diff_px(filtered, last, *right, n);
                }
            }
        }
    }
    *slots = changed ? bit : (*slots | bit);
    return changed;
}
#endif
