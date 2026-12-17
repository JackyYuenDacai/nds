// SPDX-License-Identifier: LGPL-2.1
#ifndef T113_SCALER_H
#define T113_SCALER_H

#include <stdint.h>
#include <string.h>

typedef struct {
    int x, y, w, h;
} viewport;

typedef struct {
    uint8_t *base;
    int width, height, stride, bytes, bgr;
} framebuffer;

/* One scale for both axes, rounded down to an exact 4:3 pixel rectangle. */
static inline viewport fit_display(int width, int height, int stacked, int fill)
{
    int units = width / 4;
    int rows = stacked ? 6 : 3;
    if (height / rows < units) units = height / rows;
    int w = fill ? width : units * 4;
    int h = fill ? height / (stacked ? 2 : 1) : units * 3;
    return (viewport){(width - w) / 2, stacked ? 0 : (height - h) / 2, w, h};
}

static inline uint32_t pixel_rgb(const uint8_t *src, int bytes)
{
    if (bytes == 4) {
        uint32_t value;
        memcpy(&value, src, 4);
        return value & 0xffffff;
    }
    uint16_t value;
    memcpy(&value, src, 2);
    unsigned r = value >> 11, g = (value >> 5) & 63, b = value & 31;
    return ((r * 255 / 31) << 16) | ((g * 255 / 63) << 8) | (b * 255 / 31);
}

static inline int map_touch(viewport box, int x, int y, int *dx, int *dy)
{
    if (x < box.x || x >= box.x + box.w || y < box.y || y >= box.y + box.h)
        return 0;
    *dx = (x - box.x) * 256 / box.w;
    *dy = (y - box.y) * 192 / box.h;
    return 1;
}

static inline int valid_blit(const framebuffer *fb, viewport dst,
                             int sw, int sh, int pitch, int bytes)
{
    return sw > 0 && sh > 0 && (bytes == 2 || bytes == 4) && pitch / bytes >= sw &&
           dst.x >= 0 && dst.y >= 0 && dst.w > 0 && dst.h > 0 &&
           dst.w <= fb->width - dst.x && dst.h <= fb->height - dst.y;
}

static inline void scale_row(uint8_t *row, const uint8_t *line, const int *columns,
                             int width, int src_bytes, int dst_bytes, int bgr)
{
    // Keep RGB565 packed. Swapping the two 5-bit fields also works directly.
    if (src_bytes == 2 && dst_bytes == 2) {
        for (int x = 0; x < width; ++x) {
            uint16_t p;
            memcpy(&p, line + columns[x], 2);
            if (bgr) p = (p >> 11) | (p & 0x07e0) | ((p & 31) << 11);
            memcpy(row + x * 2, &p, 2);
        }
        return;
    }
    if (src_bytes == 4 && dst_bytes == 4 && !bgr) {
        for (int x = 0; x < width; ++x) {
            uint32_t p;
            memcpy(&p, line + columns[x], 4);
            p |= 0xff000000; // Keep the framebuffer opaque.
            memcpy(row + x * 4, &p, 4);
        }
        return;
    }
    // Convert the short native row before replicating pixels. This loop has
    // contiguous input and output so the compiler can use SIMD instructions.
    int last = columns[width - 1] / src_bytes;
    if (src_bytes == 2 && dst_bytes == 4 && last < 640 && last < width) {
        uint32_t expanded[640];
        for (int i = 0; i <= last; ++i) {
            uint32_t rgb = pixel_rgb(line + 2 * i, 2);
            if (bgr) rgb = ((rgb & 255) << 16) | (rgb & 0xff00) | (rgb >> 16);
            expanded[i] = rgb | 0xff000000;
        }
        for (int x = 0; x < width; ++x)
            memcpy(row + 4 * x, &expanded[columns[x] / 2], 4);
        return;
    }
    if (src_bytes == 4 && dst_bytes == 2 && last < 640 && last < width) {
        uint16_t packed[640];
        for (int i = 0; i <= last; ++i) {
            uint32_t p;
            memcpy(&p, line + 4 * i, 4);
            unsigned red = p >> 19 & 31, green = p >> 10 & 63, blue = p >> 3 & 31;
            packed[i] = (green << 5) | (bgr ? (blue << 11) | red : (red << 11) | blue);
        }
        for (int x = 0; x < width; ++x)
            memcpy(row + 2 * x, &packed[columns[x] / 4], 2);
        return;
    }
    // Convert each sampled source pixel just once, including on upscales.
    for (int x = 0; x < width;) {
        int offset = columns[x];
        uint32_t rgb = pixel_rgb(line + offset, src_bytes);
        if (bgr) rgb = ((rgb & 255) << 16) | (rgb & 0xff00) | (rgb >> 16);
        if (dst_bytes == 4) {
            uint32_t p = rgb | 0xff000000;
            do {
                memcpy(row + x * 4, &p, 4);
            } while (++x < width && columns[x] == offset);
        } else {
            uint16_t p = ((rgb >> 8) & 0xf800) | ((rgb >> 5) & 0x7e0) | ((rgb >> 3) & 31);
            do {
                memcpy(row + x * 2, &p, 2);
            } while (++x < width && columns[x] == offset);
        }
    }
}

// One bit per eight native scanlines. Compare actual pixels, including
// the software stylus, without ever reading back framebuffer or DMA memory.
enum {
    BAND_ROWS = 8, NATIVE_BANDS = 192 / BAND_ROWS,
    ALL_BANDS = (1u << NATIVE_BANDS) - 1,
    MOTION_THRESHOLD = 4, BYPASS_FRAMES = 16
};
typedef struct {
    int bytes, full_changes, bypass;
    uint8_t pixels[256 * 192 * 4];
} screen_cache;

static inline void invalidate_cache(screen_cache *cache)
{
    cache->bytes = cache->full_changes = cache->bypass = 0;
}

// Only for packed 256x192 screens. A zero bytes field forces a full redraw.
static inline uint32_t changed_bands(screen_cache *cache, const uint8_t *src, int bytes)
{
    // Avoid sustained snapshot traffic during full-screen motion. Invalidate
    // before bypassing so the first sample after a bypass always redraws.
    if (cache->bypass) {
        --cache->bypass;
        return ALL_BANDS;
    }
    size_t size = 256 * BAND_ROWS * bytes;
    uint32_t changed = 0;
    for (int i = 0; i < NATIVE_BANDS; ++i) {
        uint8_t *saved = cache->pixels + i * size;
        if (cache->bytes != bytes || memcmp(saved, src, size)) {
            memcpy(saved, src, size);
            changed |= 1u << i;
        }
        src += size;
    }
    if (cache->bytes != bytes || changed != ALL_BANDS)
        cache->full_changes = 0;
    else if (++cache->full_changes == MOTION_THRESHOLD) {
        invalidate_cache(cache);
        cache->bypass = BYPASS_FRAMES;
        return ALL_BANDS;
    }
    cache->bytes = bytes;
    return changed;
}

/* Expand a source row once. Reuse it for repeated output rows without
 * reading back uncached framebuffer memory. Scratch buffers are panel-wide. */
static inline void scale_changed(const framebuffer *fb, viewport dst,
                                 const uint8_t *src, int sw, int sh, int pitch,
                                 int bytes, uint8_t *row, int *columns, uint32_t changed)
{
    if (!changed || !src || !valid_blit(fb, dst, sw, sh, pitch, bytes)) return;

    for (int x = 0; x < dst.w; ++x)
        columns[x] = ((2 * x + 1) * sw / (2 * dst.w)) * bytes;
    int previous = -1;
    for (int y = 0; y < dst.h; ++y) {
        int sy = (2 * y + 1) * sh / (2 * dst.h);
        if (sh == 192 && !(changed & (1u << (sy / BAND_ROWS)))) continue;
        if (sy != previous) {
            const uint8_t *line = src + sy * pitch;
            scale_row(row, line, columns, dst.w, bytes, fb->bytes, fb->bgr);
            previous = sy;
        }
        memcpy(fb->base + (dst.y + y) * fb->stride + dst.x * fb->bytes,
               row, dst.w * fb->bytes);
    }
}

static inline void scale_pixels(const framebuffer *fb, viewport dst,
                                const uint8_t *src, int sw, int sh, int pitch,
                                int bytes, uint8_t *row, int *columns)
{
    scale_changed(fb, dst, src, sw, sh, pitch, bytes, row, columns, UINT32_MAX);
}
#endif
