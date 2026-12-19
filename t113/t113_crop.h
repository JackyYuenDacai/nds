#ifndef T113_CROP_H
#define T113_CROP_H

#include <linux/fb.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>

/* sunxi_fb_pan_display uses the request's resolution as the layer crop,
 * but FBIOGET_VSCREENINFO only reports the original mode and current page.
 * Verify the actual RGB565 layer before relying on this T113 behaviour. */
static bool t113_read_crop(const struct fb_var_screeninfo *mode,
                           struct fb_var_screeninfo *crop)
{
    FILE *file = fopen("/sys/class/disp/disp/attr/sys", "r");
    if (!file) return false;
    bool found = false;
    char line[640];
    while (fgets(line, sizeof(line), file)) {
        unsigned x, y, w, h, dx, dy, dw, dh;
        const char *p = strstr(line, "crop[");
        if (!p || !strstr(line, "enable ch[1] lyr[0]") ||
            !strstr(line, "fmt[ 10]") ||
            sscanf(p, "crop[%u,%u,%u,%u] frame[%u,%u,%u,%u]",
                   &x, &y, &w, &h, &dx, &dy, &dw, &dh) != 8)
            continue;
        if (!x && y == mode->yoffset && w && h && w <= mode->xres &&
            h <= mode->yres && !dx && !dy && dw == mode->xres && dh == mode->yres) {
            *crop = *mode;
            crop->xres = w;
            crop->yres = h;
            found = true;
        }
        break;
    }
    fclose(file);
    return found;
}
#endif
