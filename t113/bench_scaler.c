// SPDX-License-Identifier: LGPL-2.1
// Repeatable RAM benchmark. Both sizes use the T113 software path.
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
static double now_ms(void)
{
    LARGE_INTEGER frequency, counter;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart * 1000 / frequency.QuadPart;
}
#else
#include <time.h>
static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}
#endif
#include "scaler.h"

static int compare(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static void bench(int width, int height, int src_bytes, int dst_bytes, int moving, int reuse)
{
    enum { W = 256, H = 192, SAMPLES = 501 };
    static screen_cache cache[2];
    static uint8_t source[2][W * H * 4], target[1080 * 1240 * 4], row[1080 * 4];
    static int columns[1080];
    framebuffer fb = {target, width, height, width * dst_bytes, dst_bytes, 0};
    viewport screen = fit_display(width, height, 1, 0);
    double elapsed[SAMPLES];
    unsigned check = 0;
    memset(cache, 0, sizeof(cache));
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < W * H * 4; j++) source[i][j] = j * 37 + i;
    for (int n = -40; n < SAMPLES; n++) {
        // Change every band of each moving screen outside the timed interval.
        for (int i = 0; i < moving; i++)
            for (int y = 0; y < H; y += BAND_ROWS)
                source[i][y * W * src_bytes]++;
        double start = now_ms();
        for (int i = 0; i < 2; i++) {
            screen.y = i ? height - screen.h : 0;
            uint32_t changed = reuse ? changed_bands(&cache[i], source[i], src_bytes) : UINT32_MAX;
            scale_changed(&fb, screen, source[i], W, H, W * src_bytes, src_bytes, row, columns, changed);
        }
        double end = now_ms();
        if (n >= 0) elapsed[n] = end - start;
        check += target[(n + 40) * 97 % (width * height * dst_bytes)];
    }
    qsort(elapsed, SAMPLES, sizeof(double), compare);
    printf("2x%dx%d %d->%d bpp  moving=%d reuse=%d  median %.3f ms  p95 %.3f ms  check %u\n",
           screen.w, screen.h, src_bytes * 8, dst_bytes * 8, moving, reuse,
           elapsed[250], elapsed[475], check);
}

int main(void)
{
    for (int src = 2; src <= 4; src += 2) {
        for (int dst = 2; dst <= 4; dst += 2) {
            bench(640, 480, src, dst, 2, 0);
            for (int moving = 2; moving >= 0; --moving) {
                bench(1080, 1240, src, dst, moving, 0);
                bench(1080, 1240, src, dst, moving, 1);
            }
        }
    }
    return 0;
}
