// SPDX-License-Identifier: LGPL-2.1
#include <stdint.h>
#include <unistd.h>
#include "common.h"
#include "display.h"

// Standalone test: no SDL, emulator, input, audio, or ROM required.
int main(void)
{
    static uint32_t pixels[NDS_W * NDS_H];
    static uint16_t rgb565[NDS_W * NDS_H];
    if (display_open() != 0) return 1;
    display_game_begin(LAYOUT_MODE_N5, 1);
    for (int screen = 0; screen < 2; ++screen) {
        for (int y = 0; y < NDS_H; ++y) {
            for (int x = 0; x < NDS_W; ++x) {
                int dx = x - 128, dy = y - 96;
                int r2 = dx * dx + dy * dy;
                int mark = x == 0 || x == 255 || y == 0 || y == 191 ||
                           (r2 >= 60 * 60 && r2 < 62 * 62);
                pixels[y * NDS_W + x] = mark ? 0xaaaaaa :
                    (screen ? 0x103050 : 0x502010);
                if (screen) rgb565[y * NDS_W + x] = mark ? 0xad55 : 0x118a;
            }
        }
        if (screen)
            display_draw(rgb565, NDS_W, NDS_H, NDS_W * 2, 160, 240, 320, 240);
        else
            display_draw(pixels, NDS_W, NDS_H, NDS_W * 4, 160, 0, 320, 240);
    }
    display_present();
    sleep(5);
    display_begin(-1);
    display_close();
    return 0;
}
