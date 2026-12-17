// SPDX-License-Identifier: LGPL-2.1
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "g2d.h"

static void check_formats(void)
{
    uint8_t src[256 * 4], row[1024 * 4];
    int columns[1024];
    for (int from = 2; from <= 4; from += 2) {
        for (int hi = 0; hi < 256; ++hi) {
            // Exercise all 65536 RGB565 words and nonopaque 32-bit samples.
            for (int x = 0; x < 256; ++x) {
                uint32_t p = (hi << 8) | x | ((hi ^ x) << 16) | ((uint32_t)x << 24);
                memcpy(src + x * from, &p, from);
            }
            for (int to = 2; to <= 4; to += 2) {
                for (int bgr = 0; bgr <= 1; ++bgr) {
                    const int widths[] = {127, 256, 824};
                    for (int i = 0; i < 3; ++i) {
                        int w = widths[i];
                        for (int x = 0; x < w; ++x)
                            columns[x] = ((2 * x + 1) * 256 / (2 * w)) * from;
                        scale_row(row, src, columns, w, from, to, bgr);
                        for (int x = 0; x < w; ++x) {
                            // Reference conversion used by the original port.
                            uint32_t p = pixel_rgb(src + columns[x], from);
                            if (bgr) p = ((p & 255) << 16) | (p & 0xff00) | (p >> 16);
                            if (to == 4) p |= 0xff000000;
                            else p = ((p >> 8) & 0xf800) | ((p >> 5) & 0x7e0) | ((p >> 3) & 31);
                            assert(!memcmp(row + x * to, &p, to));
                        }
                    }
                }
            }
        }
    }
}

static void check_g2d_geometry(void)
{
    for (int src = 2; src <= 4; src += 2) {
        for (int dst = 2; dst <= 4; dst += 2) {
            for (int bgr = 0; bgr <= 1; ++bgr) {
                framebuffer fb = {NULL, 1080, 1240, 1096 * dst, dst, bgr};
                viewport rect = fit_display(1080, 1240, 1, 0);
                rect.y = 1240 - rect.h;
                t113_blit req = g2d_request(&fb, 9, 4, 1240, rect, 8, 256, 192, src);
                assert(!req.flags && !req.src.physical && !req.dst.physical);
                assert(req.src.fd == 8 && req.dst.fd == 9);
                assert(req.src.format == (src == 2 ? 10u : 4u));
                assert(req.dst.format == (dst == 2 ? 10u : 4u) + bgr);
                assert(req.src.w == 256 && req.src.h == 192);
                assert(req.dst.width == 1096 && req.dst.height == 2480);
                assert(req.dst.x == 132 && req.dst.y == 1862);
                assert(req.dst.w == 824 && req.dst.h == 618);
            }
        }
    }
}

static void check_panel(int bytes, int bgr)
{
    const int stride = 1080 * bytes + 16;
    uint8_t *storage = calloc(1240, stride);
    assert(storage);
    framebuffer fb = {storage, 1080, 1240, stride, bytes, bgr};
    uint8_t row[1080 * 4];
    int columns[1080];
    viewport dst = fit_display(1080, 1240, 1, 0);
    assert(dst.x == 128 && dst.y == 0 && dst.w == 824 && dst.h == 618);
    assert(dst.w * 3 == dst.h * 4);
    uint32_t top[] = {0xffff0000, 0xff00ff00, 0, 0xff0000ff, 0xffffffff, 0};
    uint16_t bottom[] = {0xf800, 0x07e0, 0, 0x001f, 0xffff, 0};
    scale_pixels(&fb, dst, (uint8_t *)top, 2, 2, 12, 4, row, columns);
    dst.y = fb.height - dst.h;
    assert(dst.y == 622);
    int x, y;
    assert(!map_touch(dst, 127, 622, &x, &y));
    assert(!map_touch(dst, 540, 621, &x, &y));
    assert(map_touch(dst, 128, 622, &x, &y) && x == 0 && y == 0);
    assert(map_touch(dst, 951, 1239, &x, &y) && x == 255 && y == 191);
    assert(map_touch(dst, 540, 931, &x, &y) && x == 128 && y == 96);
    scale_pixels(&fb, dst, (uint8_t *)bottom, 2, 2, 6, 2, row, columns);
    for (int y = 0; y < 1240; y++) {
        int sy = y >= 622 ? y - 622 : y;
        for (int x = 0; x < 1080; x++) {
            unsigned expected = 0;
            if (x >= 128 && x < 952 && sy < 618) {
                if (sy < 309) expected = x < 540 ? (bgr ? 255 : 0xff0000) : 0xff00;
                else expected = x < 540 ? (bgr ? 0xff0000 : 255) : 0xffffff;
            }
            assert(pixel_rgb(storage + stride * y + bytes * x, bytes) == expected);
        }
        for (int i = 1080 * bytes; i < stride; ++i)
            assert(storage[y * stride + i] == 0);
    }
    dst.x = -1;
    scale_pixels(&fb, dst, (uint8_t *)bottom, 2, 2, 6, 2, row, columns);
    assert(storage[dst.y * stride] == 0);
    free(storage);
}

static void check_reuse(int bytes, int fill)
{
    static screen_cache cache;
    static uint8_t src[256 * 192 * 4], row[1080 * 4];
    static uint8_t actual[1080 * 620 * 4], expected[1080 * 620 * 4];
    int columns[1080];
    framebuffer fb = {actual, 1080, 620, 1080 * 4, 4, 0};
    framebuffer reference = fb;
    reference.base = expected;
    viewport dst = fit_display(1080, 1240, 1, fill);
    memset(src, 0, sizeof(src));
    memset(actual, 0, sizeof(actual));
    memset(expected, 0, sizeof(expected));
    // A format change must redraw even when all source bytes are zero.
    cache.bytes = 6 - bytes;
    uint32_t all = (1u << NATIVE_BANDS) - 1;
    assert(changed_bands(&cache, src, bytes) == all);
    assert(!changed_bands(&cache, src, bytes));
    scale_changed(&fb, dst, src, 256, 192, 256 * bytes, bytes, row, columns, all);
    for (int i = 0; i < NATIVE_BANDS; ++i) {
        int first = i * BAND_ROWS * 256 * bytes;
        int last = first + BAND_ROWS * 256 * bytes - 1;
        src[first] = 0xff;
        src[last] = 0xff;
        uint32_t changed = changed_bands(&cache, src, bytes);
        assert(changed == (1u << i));
        assert(!changed_bands(&cache, src, bytes));
        scale_changed(&fb, dst, src, 256, 192, 256 * bytes, bytes, row, columns, changed);
        scale_pixels(&reference, dst, src, 256, 192, 256 * bytes, bytes, row, columns);
        assert(!memcmp(actual, expected, sizeof(actual)));
    }
    invalidate_cache(&cache);
    assert(changed_bands(&cache, src, bytes) == all);
    for (int i = 0; i < MOTION_THRESHOLD; ++i) {
        memset(src, i + 1, sizeof(src));
        assert(changed_bands(&cache, src, bytes) == all);
    }
    assert(cache.bypass == BYPASS_FRAMES);
    for (int i = 0; i < BYPASS_FRAMES; ++i) {
        memset(src, i, sizeof(src));
        assert(changed_bands(&cache, src, bytes) == all);
    }
    // Returning to the last sampled picture must still replace the most
    // recent bypassed picture, even if the old snapshot matches exactly.
    memset(src, MOTION_THRESHOLD, sizeof(src));
    assert(changed_bands(&cache, src, bytes) == all);
    assert(!changed_bands(&cache, src, bytes));
}

int main(void)
{
    check_formats();
    check_g2d_geometry();
    for (int bytes = 2; bytes <= 4; bytes += 2)
        for (int fill = 0; fill <= 1; ++fill)
            check_reuse(bytes, fill);
    viewport fill = fit_display(1080, 1240, 1, 1);
    assert(fill.w == 1080 && fill.h == 620 && !fill.x);
    viewport menu = fit_display(1080, 1240, 0, 0);
    assert(menu.w == 1080 && menu.h == 810 && menu.y == 215);
    check_panel(2, 0);
    check_panel(2, 1);
    check_panel(4, 0);
    check_panel(4, 1);
    puts("T113 scaler checks passed");
}
