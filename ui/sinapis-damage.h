/* SPDX-License-Identifier: Apache-2.0
 * Retain spatial damage across different ages of the three scanout slots.
 * All coordinates are half-open; the producer has validated dimensions <=8192.
 */
#ifndef SINAPIS_DAMAGE_H
#define SINAPIS_DAMAGE_H

#include <stdint.h>

#define SINAPIS_DAMAGE_BANDS 16

typedef struct SinapisUploadRect {
    uint32_t left, top, right, bottom;
} SinapisUploadRect;

typedef struct SinapisDamage {
    SinapisUploadRect bands[SINAPIS_DAMAGE_BANDS];
} SinapisDamage;

static inline SinapisUploadRect sinapis_union_rect(SinapisUploadRect a,
                                                    SinapisUploadRect b)
{
    if (!a.bottom) {
        return b;
    }
    if (!b.bottom) {
        return a;
    }
    return (SinapisUploadRect){
        a.left < b.left ? a.left : b.left, a.top < b.top ? a.top : b.top,
        a.right > b.right ? a.right : b.right,
        a.bottom > b.bottom ? a.bottom : b.bottom,
    };
}

static inline unsigned sinapis_band_height(unsigned height)
{
    return (height + SINAPIS_DAMAGE_BANDS - 1) / SINAPIS_DAMAGE_BANDS;
}

/* A slot may miss a publication (busy texture, retired binding or a CPU-only
 * frame). Union by stable screen coordinates, not by the order of updates. */
static inline void sinapis_damage_insert(SinapisDamage *d, SinapisUploadRect r,
                                         unsigned height)
{
    if (!height || r.top >= r.bottom || r.bottom > height || r.left >= r.right) {
        return;
    }
    unsigned rows = sinapis_band_height(height);
    for (unsigned i = r.top / rows; r.top < r.bottom; ++i) {
        SinapisUploadRect part = r;
        if (part.bottom > (i + 1) * rows) {
            part.bottom = (i + 1) * rows;
        }
        d->bands[i] = sinapis_union_rect(d->bands[i], part);
        r.top = part.bottom;
    }
}

/* Cheapest ordered cover of the nonempty bands. Charge one scanline per
 * transfer for command setup, then the exact pixel area of its bounding box.
 * At most 136 candidate boxes, independent of resolution or slot age. Adjacent
 * fullscreen bands collapse to a single transfer; holes need not be uploaded.
 * Reconstruct in reverse order: boxes span disjoint sets of scanlines. */
static inline unsigned sinapis_damage_plan(const SinapisDamage *d, unsigned width,
                                           SinapisUploadRect *out)
{
    SinapisUploadRect bands[SINAPIS_DAMAGE_BANDS];
    SinapisUploadRect best[SINAPIS_DAMAGE_BANDS];
    unsigned cost[SINAPIS_DAMAGE_BANDS + 1] = { 0 };
    unsigned start[SINAPIS_DAMAGE_BANDS];
    unsigned n = 0, count = 0;

    for (unsigned i = 0; i < SINAPIS_DAMAGE_BANDS; ++i) {
        if (d->bands[i].bottom) {
            bands[n++] = d->bands[i];
        }
    }
    for (unsigned i = 0; i < n; ++i) {
        SinapisUploadRect box = bands[i];
        cost[i + 1] = UINT32_MAX;
        for (unsigned j = i + 1; j-- > 0;) {
            box = sinapis_union_rect(box, bands[j]);
            unsigned c = cost[j] + width + (box.right - box.left) *
                                           (box.bottom - box.top);
            if (c <= cost[i + 1]) {
                cost[i + 1] = c;
                start[i] = j;
                best[i] = box;
            }
        }
    }
    while (n) {
        out[count++] = best[n - 1];
        n = start[n - 1];
    }
    return count;
}
#endif
