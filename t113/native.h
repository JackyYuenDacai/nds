// SPDX-License-Identifier: LGPL-2.1
#ifndef T113_NATIVE_H
#define T113_NATIVE_H
#include "scaler.h"
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

/* Native coordinates within the source crop. The T113 expands that
 * rectangle to the panel, keeping a two-row gap in the stacked layout. */
struct native_layout {
    int w, h;
    viewport screen[2];
};

static inline struct native_layout native_layout(int stacked, int fill)
{
    if (!stacked)
        return (struct native_layout){256,294,{{0,0,0,0},{0,51,256,192}}};
    int pad = fill ? 0 : 40, gap = fill ? 0 : 2;
    return (struct native_layout){256+2*pad,384+gap,
        {{pad,0,256,192},{pad,192+gap,256,192}}};
}

static inline int native_touch(struct native_layout view, int swapped,
                               int x, int y, int *dx, int *dy)
{
    if ((unsigned)x >= 65536 || (unsigned)y >= 65536) return 0;
    return map_touch(view.screen[!swapped], x*view.w/65536, y*view.h/65536, dx, dy);
}

static inline void native_copy(uint8_t *page, int stride, viewport dst,
                               const uint8_t *src, int bytes, uint32_t bands)
{
    uint8_t *line = page + dst.y*stride + dst.x*2;
    for (int y=0; y<192; y++, line+=stride, src+=256*bytes) {
        if (!(bands & (1u << (y / BAND_ROWS)))) continue;
        if (bytes == 2) {
            memcpy(line, src, 512);
        } else {
#if defined(__ARM_NEON) && defined(__ARMEL__)
            // Interleaved little-endian B,G,R,X to eight packed RGB565 pixels.
            for (int x=0; x<256; x+=8) {
                uint8x8x4_t c = vld4_u8(src + x*4);
                uint16x8_t red = vshll_n_u8(c.val[2], 8);
                uint16x8_t green = vshll_n_u8(c.val[1], 8);
                uint16x8_t blue = vshll_n_u8(c.val[0], 8);
                uint16x8_t rg = vsriq_n_u16(red, green, 5);
                vst1q_u16((uint16_t *)(line + x*2), vsriq_n_u16(rg, blue, 11));
            }
#else
            for (int x=0; x<256; x++) {
                uint32_t p;
                memcpy(&p, src+x*4, 4);
                uint16_t value = ((p>>8)&0xf800) | ((p>>5)&0x7e0) | ((p>>3)&31);
                memcpy(line+x*2, &value, 2);
            }
#endif
        }
    }
}
#endif
