// SPDX-License-Identifier: LGPL-2.1
#ifndef T113_G2D_H
#define T113_G2D_H

#include <stddef.h>
#include "scaler.h"

// T113 Linux 5.4 enhanced bitblt ABI. See include/linux/g2d_driver.h in
// https://github.com/MYIR-ALLWINNER/myir-t1-kernel/tree/develop-yt113x-L5.4.61
// Use DMA-BUF descriptors for both images. All address fields stay zero.
enum {
    T113_BITBLT = 0x55,
    T113_XRGB8888 = 4, T113_XBGR8888 = 5,
    T113_RGB565 = 10, T113_BGR565 = 11
};

typedef struct {
    uint32_t buffer, color, format, low[3], high[3];
    uint32_t width, height, align[3];
    int32_t x, y;
    uint32_t w, h, coordinate[2], gamut, premultiplied;
    uint8_t alpha, padding[3];
    uint32_t alpha_mode;
    int32_t fd;
    uint32_t physical, range;
} t113_image;

typedef struct {
    uint32_t flags;
    t113_image src, dst;
} t113_blit;

_Static_assert(sizeof(t113_image) == 108 && offsetof(t113_image, fd) == 96 &&
               offsetof(t113_image, x) == 56 && sizeof(t113_blit) == 220,
               "Unexpected T113 G2D ABI");

static inline uint32_t g2d_format(int bytes, int bgr)
{
    if (bytes == 2) return bgr ? T113_BGR565 : T113_RGB565;
    return bgr ? T113_XBGR8888 : T113_XRGB8888;
}

// The engine derives pitch from image width. Use the complete padded row
// for addressing, and clip only the requested part of the visible page.
static inline t113_blit g2d_request(const framebuffer *fb, int output_fd,
                                    int xoffset, int yoffset, viewport rect,
                                    int input_fd, int sw, int sh, int bytes)
{
    return (t113_blit){
        .src = {
            .buffer = 1, .format = g2d_format(bytes, 0), .fd = input_fd,
            .width = sw, .height = sh, .w = sw, .h = sh, .alpha = 255
        },
        .dst = {
            .buffer = 1, .format = g2d_format(fb->bytes, fb->bgr), .fd = output_fd,
            .width = fb->stride / fb->bytes, .height = yoffset + fb->height,
            .x = xoffset + rect.x, .y = yoffset + rect.y,
            .w = rect.w, .h = rect.h, .alpha = 255
        }
    };
}

void t113_g2d_open(int fd, const framebuffer *fb, int xoffset, int yoffset);
void t113_g2d_close(void);
// 1 completed, 0 bypassed, -1 failed and requires a full software redraw.
int t113_g2d_draw(const framebuffer *fb, viewport dst, const void *src,
                  int sw, int sh, int pitch, int bytes);

#endif
