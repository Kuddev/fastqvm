/* SPDX-License-Identifier: Apache-2.0 */
#ifndef SINAPIS_DIRECT_H
#define SINAPIS_DIRECT_H

#include "sinapis-damage.h"
#include "sinapis-pixels.h"

/* Direct readback writes every pixel into a leased slot. Normalize each row
 * exactly once. Find both ends of each band independently: a blinking cursor
 * and a clock update should not upload the intervening unchanged scanlines. */
static inline SinapisUploadRect sinapis_direct_band(uint8_t *out,
                                                    const uint8_t *previous,
                                                    size_t stride, unsigned width,
                                                    unsigned top, unsigned stop)
{
    unsigned l = width, r = 0;

    if (!previous) {
        for (unsigned y = top; y < stop; ++y) {
            normalize_direct_row(out + y * stride, NULL, width, &l, &r);
        }
        return (SinapisUploadRect){ 0, top, width, stop };
    }

    for (; top < stop; ++top) {
        size_t off = top * stride;
        normalize_direct_row(out + off, previous + off, width, &l, &r);
        if (r) {
            break;
        }
    }
    if (top == stop) {
        return (SinapisUploadRect){ 0 };
    }

    unsigned bottom = stop - 1;
    for (; bottom > top; --bottom) {
        size_t off = bottom * stride;
        unsigned bl = width, br = 0;
        normalize_direct_row(out + off, previous + off, width, &bl, &br);
        if (br) {
            l = bl < l ? bl : l;
            r = br > r ? br : r;
            break;
        }
    }
    /* Both edge rows are complete. Damage can only grow. For wide changes,
     * repair the covered middle without streaming the old image through the
     * cache. Keep the comparisons on the two margins in full vector groups. */
    for (unsigned y = top + 1; y < bottom; ++y) {
        size_t off = y * stride;
        uint8_t *row = out + off;
        const uint8_t *last = previous + off;
        unsigned start = (l + 15) & ~15u;
        unsigned end = r & ~15u;
        if (l == 0 && r == width) {
            normalize_direct_row(row, NULL, width, &l, &r);
        } else if (end >= start + 256) {
            unsigned xl = width, xr = 0;
            normalize_direct_row(row, last, start, &l, &r);
            normalize_direct_row(row + 4 * start, NULL, end - start, &l, &r);
            normalize_direct_row(row + 4 * end, last + 4 * end, width - end,
                                 &xl, &xr);
            r = end + xr > r ? end + xr : r;
        } else {
            normalize_direct_row(row, last, width, &l, &r);
        }
    }
    return (SinapisUploadRect){ l, top, r, bottom + 1 };
}

#endif
