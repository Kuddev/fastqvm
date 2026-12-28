/* SPDX-License-Identifier: Apache-2.0
 * Build standalone with cc -std=c11 -I. tests/unit/test-reimv-damage.c.
 * Exercise sparse damage, a slot that skipped presents, and dense frames.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ui/sinapis-damage.h"

int main(void)
{
    const unsigned width = 786, height = 1704;
    SinapisDamage d = { 0 };
    SinapisUploadRect boxes[SINAPIS_DAMAGE_BANDS];
    SinapisUploadRect full = { 0, 0, width, height };
    SinapisUploadRect updates[] = {
        { 0, 0, 40, 20 }, { 737, 1680, width, height },
        { 50, 980, 120, 1000 }, { 70, 965, 98, 990 },
    };
    unsigned pixels = 0;

    assert(!sinapis_damage_plan(&d, width, boxes));
    for (unsigned i = 0; i < sizeof(updates) / sizeof(*updates); i++) {
        sinapis_damage_insert(&d, updates[i], height);
    }
    unsigned n = sinapis_damage_plan(&d, width, boxes);
    assert(n > 1 && n <= SINAPIS_DAMAGE_BANDS);
    for (unsigned i = 0; i < n; i++) {
        SinapisUploadRect r = boxes[i];
        assert(r.left < r.right && r.right <= width);
        assert(r.top < r.bottom && r.bottom <= height);
        assert(i == 0 || boxes[i - 1].top >= r.bottom);
        pixels += (r.right - r.left) * (r.bottom - r.top);
    }
    for (unsigned i = 0; i < sizeof(updates) / sizeof(*updates); i++) {
        SinapisUploadRect u = updates[i];
        for (unsigned y = u.top; y < u.bottom; y++) {
            unsigned hits = 0;
            for (unsigned j = 0; j < n; j++) {
                SinapisUploadRect r = boxes[j];
                hits += r.top <= y && y < r.bottom &&
                        r.left <= u.left && u.right <= r.right;
            }
            assert(hits == 1);
        }
    }
    assert(pixels < width * height);
    printf("sparse example: %u boxes, %u vs %u BGRA bytes\n",
           n, pixels * 4, width * height * 4);
    sinapis_damage_insert(&d, full, height);
    assert(sinapis_damage_plan(&d, width, boxes) == 1);
    assert(!memcmp(&full, boxes, sizeof(full)));
    return 0;
}
