// SPDX-License-Identifier: LGPL-2.1
#include <fcntl.h>
#include <linux/fb.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "common.h"
#include "display.h"
#include "g2d.h"

static framebuffer fb;
static void *mapping = MAP_FAILED;
static size_t length;
static uint8_t *row;
static int *columns;
static int mode = -2, fill, reuse;
static screen_cache previous[2];

#if defined(T113_PERF)
static unsigned reused;
unsigned display_reused(void)
{
    return __atomic_load_n(&reused, __ATOMIC_RELAXED);
}
#endif

static void invalidate_screens(void)
{
    invalidate_cache(&previous[0]);
    invalidate_cache(&previous[1]);
}

void display_close(void)
{
    t113_g2d_close();
    if (mapping != MAP_FAILED) munmap(mapping, length);
    mapping = MAP_FAILED;
    free(row);
    free(columns);
    row = NULL;
    columns = NULL;
    fb.base = NULL;
    mode = -2;
}

int display_open(void)
{
    struct fb_fix_screeninfo f;
    struct fb_var_screeninfo v;
    const char *path = getenv("NDS_FB");
    const char *scaling = getenv("NDS_SCALE");
    const char *cache = getenv("NDS_REUSE");
    reuse = !cache || strcmp(cache, "0");
    fill = scaling && !strcmp(scaling, "fill");
    int fd = open(path ? path : "/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0 || ioctl(fd, FBIOGET_FSCREENINFO, &f) < 0 ||
        ioctl(fd, FBIOGET_VSCREENINFO, &v) < 0) {
        perror("T113 framebuffer");
        if (fd >= 0) close(fd);
        return -1;
    }
    int bytes = v.bits_per_pixel / 8;
    int rgb565 = v.bits_per_pixel == 16 && v.green.offset == 5 &&
                 v.green.length == 6 && v.red.length == 5 && v.blue.length == 5;
    int rgb888 = v.bits_per_pixel == 32 && v.green.offset == 8 &&
                 v.green.length == 8 && v.red.length == 8 && v.blue.length == 8;
    unsigned high = rgb565 ? 11 : 16;
    uint64_t end_x = ((uint64_t)v.xoffset + v.xres) * bytes;
    uint64_t end_y = (uint64_t)v.yoffset + v.yres;
    if (f.type != FB_TYPE_PACKED_PIXELS || f.visual != FB_VISUAL_TRUECOLOR ||
        (!rgb565 && !rgb888) || v.nonstd || v.grayscale ||
        v.red.msb_right || v.blue.msb_right || v.green.msb_right ||
        !((v.red.offset == high && !v.blue.offset) ||
          (v.blue.offset == high && !v.red.offset)) ||
        v.xres < 4 || v.yres < 6 || v.xres > 8192 || v.yres > 8192 ||
        end_x > f.line_length || end_y * f.line_length > f.smem_len ||
        f.smem_len > INT32_MAX) {
        fprintf(stderr, "Unsupported fbdev mode %ux%u, %u bpp, stride %u\n",
                v.xres, v.yres, v.bits_per_pixel, f.line_length);
        close(fd);
        return -1;
    }
    length = f.smem_len;
    mapping = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED) perror("T113 mmap");
    if (mapping == MAP_FAILED) {
        close(fd);
        return -1;
    }
    row = malloc(v.xres * bytes);
    columns = malloc(v.xres * sizeof(*columns));
    if (!row || !columns) {
        close(fd);
        display_close();
        return -1;
    }
    fb = (framebuffer){(uint8_t *)mapping + v.yoffset * f.line_length + v.xoffset * bytes,
                       v.xres, v.yres, f.line_length, bytes, v.blue.offset != 0};
    viewport screen = fit_display(fb.width, fb.height, 1, fill);
    fprintf(stderr, "T113 fbdev %dx%d, %u bpp, stacked screens %dx%d\n",
            fb.width, fb.height, v.bits_per_pixel, screen.w, screen.h);
    t113_g2d_open(fd, &fb, v.xoffset, v.yoffset);
    close(fd);
    return 0;
}

void display_begin(int next)
{
    if (!fb.base || mode == next) return;
    mode = next;
    invalidate_screens();
    for (int y = 0; y < fb.height; ++y)
        memset(fb.base + y * fb.stride, 0, fb.width * fb.bytes);
}

// The evdev coordinates have been normalized to the range 0..65535.
int display_touch(int layout, int swapped, int x, int y, int *dx, int *dy)
{
    if (layout != LAYOUT_MODE_N5 && (layout != LAYOUT_MODE_N3 || swapped))
        return 0;
    int stacked = layout == LAYOUT_MODE_N5;
    viewport box = fit_display(fb.width, fb.height, stacked, stacked && fill);
    if (stacked && !swapped) box.y = fb.height - box.h;
    return map_touch(box, x * fb.width / 65536, y * fb.height / 65536, dx, dy);
}

void display_draw(const void *pixels, int width, int height, int pitch,
                  int x, int y, int w, int h)
{
    if (!fb.base || width <= 0) return;
    viewport dst = fit_display(fb.width, fb.height, 0, 0);
    // N05 uses the full portrait height. Other layouts and menu surfaces
    // have coordinates in the original 640 x 480 virtual canvas.
    if (mode == LAYOUT_MODE_N5 && w == 320 && h == 240) {
        dst = fit_display(fb.width, fb.height, 1, fill);
        if (y) dst.y = fb.height - dst.h;
    } else {
        dst.x += x * dst.w / LAYOUT_BG_W;
        dst.y += y * dst.h / LAYOUT_BG_H;
        dst.w = w * dst.w / LAYOUT_BG_W;
        dst.h = h * dst.h / LAYOUT_BG_H;
    }
    int bytes = pitch / width;
    if (!pixels || !valid_blit(&fb, dst, width, height, pitch, bytes)) return;
    int native = width == NDS_W && height == NDS_H;
    int stacked = mode == LAYOUT_MODE_N5 && w == 320 && h == 240;
    int single = mode == LAYOUT_MODE_N3 && w == LAYOUT_BG_W && h == LAYOUT_BG_H;
    uint32_t changed = UINT32_MAX;
    if (reuse && native && pitch == width * bytes && (stacked || single)) {
        changed = changed_bands(&previous[stacked && y], pixels, bytes);
        if (!changed) {
#if defined(T113_PERF)
            __atomic_fetch_add(&reused, 1, __ATOMIC_RELAXED);
#endif
            return;
        }
    } else {
        // Overlays can cover a previously drawn screen. Restore it on
        // the next pass even if the game pixels underneath did not change.
        invalidate_screens();
    }
    if (native || (width == NDS_Wx2 && height == NDS_Hx2)) {
        int result = t113_g2d_draw(&fb, dst, pixels, width, height, pitch, bytes);
        if (result > 0) return;
        if (result < 0) {
            // A failed blit may have partially overwritten the destination.
            invalidate_screens();
            changed = UINT32_MAX;
        }
    }
    scale_changed(&fb, dst, pixels, width, height, pitch, bytes, row, columns, changed);
}
