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
#include "native.h"
#include "t113_crop.h"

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

/* The display thread owns all page state except the published touch layout.
 * A pan waits for vblank, so release the emulator buffers before presenting. */
static struct {
    int fd, front, layout, armed, mask, check, touch;
    unsigned dirty, changed;
    uint32_t stale[2][2]; // [page][screen] bands changed since this page was visible
    struct native_layout view;
    struct fb_var_screeninfo full;
} de = {.fd=-1, .layout=-1, .touch=-1};

static int de_open(int fd, struct fb_fix_screeninfo f, struct fb_var_screeninfo v)
{
    struct fb_var_screeninfo active;
    const char *enable = getenv("NDS_DE"), *g2d = getenv("NDS_G2D");
    if ((enable && !strcmp(enable,"0")) || !g2d || strcmp(g2d,"0") ||
        access("/dev/disp", F_OK) || v.xres != 1080 || v.yres != 1240 ||
        v.xoffset || v.yoffset || v.xres_virtual != 1080 || v.yres_virtual < 2480 ||
        v.bits_per_pixel != 16 || v.red.offset != 11 || f.line_length != 2160 ||
        f.smem_len < 2480*2160 || !f.ypanstep || 1240 % f.ypanstep ||
        !t113_read_crop(&v, &active) || active.xres != v.xres || active.yres != v.yres)
        return 0;
    de.fd = fd;
    de.full = v;
    de.front = 0;
    return 1;
}

static void de_restore(void)
{
    if (de.layout < 0) return;
    if (ioctl(de.fd, FBIOPAN_DISPLAY, &de.full) < 0)
        perror("NDS restore framebuffer");
    de.front = de.armed = de.mask = 0;
    de.layout = -1;
    __atomic_store_n(&de.touch, -1, __ATOMIC_RELEASE);
    mode = -2; // Force software to repaint both screens and borders.
}

void display_game_begin(int layout, int allow_native)
{
    if (!allow_native || de.fd < 0 ||
        (layout != LAYOUT_MODE_N5 && layout != LAYOUT_MODE_N3)) {
        display_begin(layout);
        return;
    }
    if (layout != de.layout) {
        de.view = native_layout(layout == LAYOUT_MODE_N5, fill);
        de.layout = layout;
        invalidate_screens();
        for (int p=0; p<2; p++) de.stale[p][0] = de.stale[p][1] = ALL_BANDS;
        de.dirty = 3;
        de.check = 1;
    }
    de.changed = 0;
    de.armed = 1;
    de.mask = 0;
    mode = layout;
}

static int de_draw(const void *pixels, int width, int height, int pitch,
                   int y, int w, int h)
{
    int stacked = de.layout == LAYOUT_MODE_N5;
    if (width != 256 || height != 192 || (pitch != 512 && pitch != 1024) ||
        !pixels || w != (stacked ? 320 : 640) || h != (stacked ? 240 : 480))
        return 0;
    int screen = !stacked || y != 0;
    unsigned back = de.front ^ 1;
    uint8_t *page = (uint8_t *)mapping + back * fb.stride * fb.height;
    if (de.dirty & (1u << back)) {
        for (int i = 0; i < de.view.h; i++)
            memset(page+i*fb.stride, 0, de.view.w*2);
        de.dirty &= ~(1u << back);
    }
    int bytes = pitch / 256;
    uint32_t changes = reuse ? changed_bands(&previous[screen], pixels, bytes) : ALL_BANDS;
    de.changed |= changes;
    de.stale[de.front][screen] |= changes;
    uint32_t redraw = changes | de.stale[back][screen];
    if (redraw) {
        native_copy(page, fb.stride, de.view.screen[screen], pixels, bytes, redraw);
        de.stale[back][screen] = 0;
    }
#if defined(T113_PERF)
    else __atomic_fetch_add(&reused, 1, __ATOMIC_RELAXED);
#endif
    de.mask |= 1 << screen;
    return 1;
}

void display_present(void)
{
    if (!de.armed) return;
    de.armed = 0;
    if (de.mask != (de.layout == LAYOUT_MODE_N5 ? 3 : 2)) {
        invalidate_screens();
        return;
    }
    if (!de.changed) return;
    struct fb_var_screeninfo pan = de.full;
    pan.xres = de.view.w;
    pan.yres = de.view.h;
    pan.yoffset = (de.front ^ 1) * de.full.yres;
    if (ioctl(de.fd, FBIOPAN_DISPLAY, &pan) < 0) goto fail;
    de.front ^= 1;
    if (de.check) {
        struct fb_var_screeninfo actual, full = de.full;
        full.yoffset = pan.yoffset;
        if (!t113_read_crop(&full, &actual) ||
            actual.xres != pan.xres || actual.yres != pan.yres) goto fail;
        de.check = 0;
        fprintf(stderr,"NDS DE: %ux%u crop, 1080x1240 output\n",pan.xres,pan.yres);
        __atomic_store_n(&de.touch, de.layout, __ATOMIC_RELEASE);
    }
    return;
fail:
    fprintf(stderr,"NDS DE unavailable, reverting to software\n");
    de_restore();
    close(de.fd);
    de.fd = -1;
}

void display_close(void)
{
    de_restore();
    if (de.fd >= 0) close(de.fd);
    de.fd = -1;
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
    if (de_open(fd, f, v)) return 0;
    t113_g2d_open(fd, &fb, v.xoffset, v.yoffset);
    close(fd);
    return 0;
}

void display_begin(int next)
{
    de_restore();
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
    if (__atomic_load_n(&de.touch, __ATOMIC_ACQUIRE) == layout)
        return native_touch(native_layout(stacked, fill), swapped, x, y, dx, dy);
    viewport box = fit_display(fb.width, fb.height, stacked, stacked && fill);
    if (stacked && !swapped) box.y = fb.height - box.h;
    return map_touch(box, x * fb.width / 65536, y * fb.height / 65536, dx, dy);
}

void display_draw(const void *pixels, int width, int height, int pitch,
                  int x, int y, int w, int h)
{
    if (!fb.base || width <= 0) return;
    if (de.armed) {
        if (de_draw(pixels,width,height,pitch,y,w,h)) return;
        display_begin(mode);
    }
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
