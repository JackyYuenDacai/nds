// SPDX-License-Identifier: LGPL-2.1
// Only included by nds_video.c in the separate diagnostic build.
#ifndef T113_PERF_H
#define T113_PERF_H

#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include "display.h"

// One writer per counter. Cumulative uint32_t differences tolerate wraparound.
// A frame crossing a sampling boundary can be counted in the next interval.
static uint32_t perf_completed, perf_video_us;

static uint64_t perf_us(clockid_t clock)
{
    struct timespec t;
    if (clock_gettime(clock, &t)) return 0;
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static void perf_finish_video(uint64_t start)
{
    uint32_t elapsed = perf_us(CLOCK_MONOTONIC) - start;
    __atomic_fetch_add(&perf_video_us, elapsed, __ATOMIC_RELAXED);
    __atomic_fetch_add(&perf_completed, 1, __ATOMIC_RELEASE);
}

// Called on the emulator thread once per unskipped update_screen.
// The core frame counter also advances on frames skipped by DraStic.
static void perf_update(uint64_t frame, int busy)
{
    static uint64_t start, cpu_start, base_frame, last_frame, last_update;
    static uint32_t updates, missed, base_completed, base_video_us, base_reused;
    uint64_t now = perf_us(CLOCK_MONOTONIC);
    int reset = !start || frame < last_frame || frame - last_frame > 120 ||
                now - last_update > 1000000;
    last_update = now;
    last_frame = frame;
    if (!reset) {
        updates++;
        missed += busy;
        if (now - start < 5000000) return;
    }
    uint64_t cpu = perf_us(CLOCK_PROCESS_CPUTIME_ID);
    uint32_t completed = __atomic_load_n(&perf_completed, __ATOMIC_ACQUIRE);
    uint32_t video_us = __atomic_load_n(&perf_video_us, __ATOMIC_RELAXED);
    uint32_t reused = display_reused();
    if (!reset) {
        double elapsed = (now - start) / 1e6;
        uint32_t count = completed - base_completed;
        fprintf(stderr, "[t113-perf] %.2fs emulated=%.2f/s submitted=%.2f/s "
                "video=%.2f/s busy=%u/%u video_ms=%.2f cpu=%.1f%% reused=%.2f/s\n",
                elapsed, (frame - base_frame) / elapsed, updates / elapsed,
                count / elapsed, missed, updates,
                count ? (video_us - base_video_us) / (1000.0 * count) : 0.0,
                (cpu - cpu_start) / (elapsed * 10000.0), (reused - base_reused) / elapsed);
    }
    start = now;
    cpu_start = cpu;
    base_frame = frame;
    base_completed = completed;
    base_video_us = video_us;
    base_reused = reused;
    updates = missed = 0;
}
#endif
