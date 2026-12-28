/* SPDX-License-Identifier: Apache-2.0
 * Standalone: cc -std=c11 -O2 -I. tests/unit/test-reimv-direct.c
 * Also exercise -DSINAPIS_SCALAR, -msse2 and -mavx2 where available.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "ui/sinapis-direct.h"

static uint32_t seed = 42;

static uint32_t next_value(void)
{
    seed = seed * 1664525u + 1013904223u;
    return seed;
}

/* Compare every pixel and exact half-open bounds with an independent byte
 * scanner, including rows outside the band and deliberately unaligned data. */
static void check_band(unsigned width, unsigned height, unsigned pad, unsigned mode)
{
    size_t stride = 4 * width + pad, size = (height + 2) * stride + 16;
    uint8_t *prev = malloc(size), *cur = malloc(size), *expected = malloc(size);
    unsigned top = 1, stop = top + height, x0 = width, x1 = 0, y0 = stop, y1 = 0;
    unsigned offset = next_value() % 16;
    assert(prev && cur && expected);
    memset(prev, 0xa5, size);
    for (unsigned y = top; y < stop; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            uint8_t *p = prev + offset + y * stride + 4 * x;
            p[0] = next_value() >> 24;
            p[1] = next_value() >> 24;
            p[2] = next_value() >> 24;
            p[3] = 255;
        }
    }
    memcpy(cur, prev, size);
    unsigned single = next_value() % width;
    for (unsigned y = top; y < stop; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            uint8_t *p = cur + offset + y * stride + 4 * x;
            if ((next_value() >> 28) < mode + 1) {
                p[3] = next_value() >> 24;
            }
            /* First frame, alpha only, one-row band, dense, wide interior
             * expanding on both sides, and scattered partial updates. */
            if ((mode == 2 && y == top + height / 2 && x == single) ||
                mode == 3 ||
                (mode == 4 && ((x > 24 && x + 35 < width) || y == top + height / 2)) ||
                (mode == 5 && (next_value() >> 24) < 3)) {
                p[next_value() % 3] ^= 1;
            }
        }
    }
    memcpy(expected, cur, size);
    for (unsigned y = top; y < stop; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            size_t pos = offset + y * stride + 4 * x;
            expected[pos + 3] = 255;
            if (!mode || memcmp(prev + pos, expected + pos, 4)) {
                x0 = x < x0 ? x : x0;
                x1 = x + 1 > x1 ? x + 1 : x1;
                y0 = y < y0 ? y : y0;
                y1 = y + 1;
            }
        }
    }
    SinapisUploadRect r = sinapis_direct_band(cur + offset, mode ? prev + offset : NULL,
                                             stride, width, top, stop);
    assert(!memcmp(cur, expected, size));
    assert(r.left == (x1 ? x0 : 0) && r.right == x1);
    assert(r.top == (y1 ? y0 : 0) && r.bottom == y1);
    free(expected);
    free(cur);
    free(prev);
}

static void check_sparse_plan(void)
{
    const unsigned width = 1179, height = 2556, rows = sinapis_band_height(height);
    size_t stride = width * 4, size = height * stride;
    uint8_t *prev = malloc(size), *cur = malloc(size);
    SinapisDamage damage = { 0 };
    SinapisUploadRect boxes[SINAPIS_DAMAGE_BANDS];
    const unsigned xs[] = { 11, 1040, 23 }, ys[] = { 40, 1310, 2400 };
    assert(prev && cur);
    memset(prev, 255, size);
    memcpy(cur, prev, size);
    for (unsigned i = 0; i < 3; ++i) {
        for (unsigned y = ys[i]; y < ys[i] + 10; ++y) {
            memset(cur + y * stride + 4 * xs[i], 0, 80 * 4);
        }
    }
    for (unsigned top = 0; top < height; top += rows) {
        unsigned stop = top + rows < height ? top + rows : height;
        damage.bands[top / rows] = sinapis_direct_band(cur, prev, stride, width, top, stop);
    }
    assert(sinapis_damage_plan(&damage, width, boxes) == 3);
    for (unsigned i = 0; i < 3; ++i) {
        SinapisUploadRect r = boxes[2 - i];
        assert(r.left == xs[i] && r.right == xs[i] + 80);
        assert(r.top == ys[i] && r.bottom == ys[i] + 10);
    }
    free(cur);
    free(prev);
}

/* Independent byte sums, rather than box_row on both sides. Cover every
 * SIMD tail, clipped final rows and unaligned inputs with different pitches. */
static void check_box_rows(void)
{
    uint8_t src[4 * (4 * 129 + 31) + 16];
    uint8_t actual[4 * 129 + 32], expected[sizeof(actual)];

    for (unsigned scale = 2; scale <= 4; scale *= 2) {
        for (unsigned ny = 1; ny <= scale; ++ny) {
            for (unsigned w = 1; w <= 129; ++w) {
                unsigned stride = 4 * w + next_value() % 32;
                unsigned off = next_value() % 16;
                for (size_t i = 0; i < sizeof(src); ++i) {
                    src[i] = next_value() >> 24;
                }
                memset(actual, 0x5a, sizeof(actual));
                memcpy(expected, actual, sizeof(actual));
                for (unsigned x = 0; x < w; x += scale) {
                    unsigned nx = w - x < scale ? w - x : scale;
                    unsigned n = nx * ny;
                    uint8_t *out = expected + off + (x / scale) * 4;
                    for (unsigned c = 0; c < 3; ++c) {
                        unsigned sum = 0;
                        for (unsigned j = 0; j < ny; ++j) {
                            for (unsigned i = 0; i < nx; ++i) {
                                sum += src[off + j * stride + 4 * (x + i) + c];
                            }
                        }
                        out[c] = (sum + n / 2) / n;
                    }
                    out[3] = 255;
                }
                box_row(actual + off, src + off, stride, w, ny, scale);
                assert(!memcmp(actual, expected, sizeof(actual)));
            }
        }
    }
}

/* Rotate three fallback slots through dense motion, static/alpha-only
 * repeats, a sparse change and a discarded publication. Stale slots get
 * no scratch buffer: the filter must write them directly. */
static void check_fallback(unsigned scale, unsigned ny)
{
    enum { width = 67, pitch = width * 4 + 7 };
    uint8_t src[pitch * 4], dst[3][pitch], scratch[pitch], expected[pitch];
    uint8_t slots = 0;
    const uint8_t *last = NULL;
    unsigned n = (width + scale - 1) / scale;
    memset(dst, 0x5a, sizeof(dst));
    memset(expected, 0x5a, sizeof(expected));
    for (unsigned i = 0; i < 18; ++i) {
        unsigned slot = i % 3;
        if (last == dst[slot]) {
            slot = (slot + 1) % 3;
        }
        uint8_t bit = 1u << slot;
        if (i < 6 || i == 12) {
            memset(src, i * 11, sizeof(src));
        } else if (i == 10 || i == 15) {
            src[4 * (width - 1)] ^= 0x80;
            src[4 * scale + 1] ^= 0x80;
        }
        src[3] = i;
        box_row(expected, src, pitch, width, ny, scale);
        unsigned x0 = n, x1 = 0;
        for (unsigned x = 0; x < n; ++x) {
            if (!last || memcmp(expected + 4 * x, last + 4 * x, 4)) {
                x0 = x < x0 ? x : x0;
                x1 = x + 1;
            }
        }
        unsigned left = last ? n : 0, right = last ? 0 : n;
        bool changed = sinapis_convert_row(dst[slot], src, last, pitch, width,
                                           ny, scale, (slots & bit) ? scratch : NULL,
                                           bit, &slots, &left, &right);
        assert(changed == (x1 != 0) && left == x0 && right == x1);
        assert(!memcmp(dst[slot], expected, pitch));
        assert(slots & bit);
        if (changed) {
            assert(slots == bit);
            if (i == 12) {
                slots = 0; /* Cancel: last still points at the prior image. */
            } else {
                last = dst[slot];
            }
        }
        for (unsigned j = 0; j < 3; ++j) {
            assert(!(slots & (1u << j)) || !memcmp(dst[j], last, pitch));
        }
    }
}

int main(void)
{
    const unsigned wide[] = { 255, 256, 257, 319, 320, 321, 786, 1179, 2556, 8192 };
    for (unsigned mode = 0; mode < 6; ++mode) {
        for (unsigned w = 1; w <= 65; ++w) {
            for (unsigned h = 1; h <= 9; ++h) {
                check_band(w, h, next_value() % 64, mode);
            }
        }
        for (unsigned i = 0; i < sizeof(wide) / sizeof(*wide); ++i) {
            unsigned w = wide[i];
            check_band(w, 7, 0, mode);
            check_band(w, 33, (64 - (4 * w % 64)) % 64, mode);
        }
    }
    for (unsigned scale = 1; scale <= 4; scale *= 2) {
        for (unsigned ny = 1; ny <= scale; ++ny) {
            check_fallback(scale, ny);
        }
    }
    check_box_rows();
    puts("PASS: 774 scaled rows vs byte sums, including clipped edges");
    puts("PASS: 126 fallback rows, slot rotation, static reuse and cancellation");
    check_sparse_plan();
    puts("PASS: 3630 direct bands, exact pixels, padding and bounds; 3 sparse boxes (9600 bytes)");
    return 0;
}
