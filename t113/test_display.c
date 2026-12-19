// SPDX-License-Identifier: LGPL-2.1
#undef NDEBUG
#include <assert.h>
#include <linux/fb.h>
#include <sys/ioctl.h>

// Simulate the sunxi driver's scanout and readback without opening /dev/fb0.
static struct fb_var_screeninfo active;
static int pans, reject;
static int test_ioctl(int fd, unsigned long request, void *arg)
{
    (void)fd;
    if (request != FBIOPAN_DISPLAY) return -1;
    active = *(struct fb_var_screeninfo *)arg;
    ++pans;
    return 0;
}
#define T113_CROP_H
#define t113_read_crop(var, result) (!reject && (var)->yoffset == active.yoffset && (*(result) = active, 1))
#define ioctl test_ioctl
#include "display.c"

static uint16_t pages[2][1240][1080], top[192][256];
static uint32_t bottom[192][256];

static void draw(int layout)
{
    int stacked = layout == LAYOUT_MODE_N5;
    display_game_begin(layout, 1);
    if (stacked)
        display_draw(top, 256, 192, 512, 160, 0, 320, 240);
    display_draw(bottom, 256, 192, 1024, stacked ? 160 : 0,
                 stacked ? 240 : 0, stacked ? 320 : 640, stacked ? 240 : 480);
    display_present();
}

int main(void)
{
    memset(pages, 0xff, sizeof(pages));
    mapping = pages;
    fb = (framebuffer){mapping,1080,1240,2160,2,0};
    de.full.xres = 1080;
    de.full.yres = 1240;
    de.fd = dup(1);
    assert(de.fd >= 0);
    reuse = 1;
    for (int y=0; y<192; ++y)
        for (int x=0; x<256; ++x)
            bottom[y][x] = 0xff000000u | (x << 16) | (y << 8) | (x ^ y);
    draw(LAYOUT_MODE_N5);
    assert(active.xres == 336 && active.yres == 386 && active.yoffset == 1240);
    for (int y=0; y<192; ++y) {
        for (int x=0; x<256; ++x) {
            unsigned p = bottom[y][x];
            assert(pages[1][194+y][40+x] ==
                   (((p>>8)&0xf800) | ((p>>5)&0x7e0) | ((p>>3)&31)));
        }
    }
    assert(!pages[1][192][40] && !pages[1][193][40] && !pages[1][385][296]);
    assert(pages[1][385][336] == 0xffff && pages[1][386][0] == 0xffff);
    top[1][2] = 123;
    draw(LAYOUT_MODE_N5);
    assert(!active.yoffset && pages[0][1][42] == 123);
    bottom[191][255] = 0x0000ff00;
    draw(LAYOUT_MODE_N5);
    assert(active.yoffset == 1240 && pages[1][1][42] == 123);
    draw(LAYOUT_MODE_N5);
    assert(pans == 3 && pages[0][385][295] == 0x07e0);
    int x, y;
    assert(!display_touch(LAYOUT_MODE_N5,0,32768,32768,&x,&y));
    assert(!display_touch(LAYOUT_MODE_N5,0,0,65535,&x,&y));
    assert(display_touch(LAYOUT_MODE_N5,0,57734,65535,&x,&y) && x == 255 && y == 191);
    assert(display_touch(LAYOUT_MODE_N5,1,7802,0,&x,&y) && !x && !y);
    draw(LAYOUT_MODE_N3);
    assert(active.xres == 256 && active.yres == 294 && pages[0][242][255] == 0x07e0);
    assert(display_touch(LAYOUT_MODE_N3,0,32768,32768,&x,&y) && x == 128 && y == 96);
    assert(!display_touch(LAYOUT_MODE_N3,1,32768,32768,&x,&y));
    display_begin(-1);
    assert(!active.yoffset && active.xres == 1080 && active.yres == 1240);
    fill = 1;
    draw(LAYOUT_MODE_N5);
    assert(active.xres == 256 && active.yres == 384);
    assert(display_touch(LAYOUT_MODE_N5,0,0,32768,&x,&y) && !x && !y);
    reject = 1;
    draw(LAYOUT_MODE_N3);
    assert(de.fd == -1 && !active.yoffset && active.xres == 1080);
    display_game_begin(LAYOUT_MODE_N5, 1);
    assert(!de.armed && de.touch == -1);
    puts("T113 native display checks passed");
}
