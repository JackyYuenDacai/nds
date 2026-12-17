// SPDX-License-Identifier: LGPL-2.1
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "g2d.h"

// Linux 5.4 ION and sunxi fbdev extensions. Keep these private so builds
// work with toolchains that have dropped the old ION userspace header.
struct ion_heap { char name[32]; uint32_t type, id, reserved[3]; };
struct ion_query { uint32_t count, pad; uint64_t heaps; uint32_t reserved[2]; };
struct ion_alloc { uint64_t size; uint32_t mask, flags; int32_t fd; uint32_t pad; };
struct heap_alloc { uint64_t size; int32_t fd; uint32_t flags; uint64_t heap_flags; };
struct fb_export { int32_t fd; uint32_t flags; };

#define QUERY_ION _IOWR('I', 8, struct ion_query)
#define ALLOC_ION _IOWR('I', 0, struct ion_alloc)
#define ALLOC_HEAP _IOWR('H', 0, struct heap_alloc)
#define EXPORT_FB _IOR('F', 0x21, struct fb_export)

// One tightly packed staging image, reused after each synchronous blit.
enum { CAPACITY = 512 * 384 * 4 };
static int engine = -1, input = -1, output = -1;
static int page_x, page_y;
static void *staging = MAP_FAILED;

static int dma_alloc(const char *path)
{
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    struct heap_alloc req = {.size = CAPACITY, .fd = -1, .flags = O_RDWR | O_CLOEXEC};
    int result = ioctl(fd, ALLOC_HEAP, &req);
    close(fd);
    return result == 0 ? req.fd : -1;
}

static int ion_alloc(void)
{
    int fd = open("/dev/ion", O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    struct ion_heap heaps[32] = {0};
    struct ion_query query = {.count = 32, .heaps = (uintptr_t)heaps};
    int result = -1;
    errno = ENODEV;
    if (ioctl(fd, QUERY_ION, &query) == 0 && query.count <= 32) {
        // DMA heaps supply contiguous memory. System heaps require an IOMMU.
        const char *iommu = getenv("NDS_G2D_IOMMU");
        int system_ok = iommu ? !strcmp(iommu, "1") :
            access("/sys/bus/platform/devices/5410000.g2d/iommu_group", F_OK) == 0;
        for (int pass = 0; pass <= system_ok && result < 0; ++pass) {
            for (unsigned i = 0; i < query.count; ++i) {
                if (heaps[i].type != (pass ? 0u : 2u) || heaps[i].id >= 32) continue;
                struct ion_alloc req = {
                    .size = CAPACITY, .mask = 1u << heaps[i].id, .fd = -1
                };
                if (ioctl(fd, ALLOC_ION, &req) == 0 && req.fd >= 0) {
                    result = req.fd;
                    break;
                }
            }
        }
    }
    close(fd);
    return result;
}

static int sync_dma(int fd, uint64_t flags)
{
    struct dma_buf_sync sync = {.flags = flags};
    int result;
    do {
        result = ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
    } while (result < 0 && (errno == EINTR || errno == EAGAIN));
    return result;
}

void t113_g2d_close(void)
{
    if (staging != MAP_FAILED) munmap(staging, CAPACITY);
    if (input >= 0) close(input);
    if (output >= 0) close(output);
    if (engine >= 0) close(engine);
    staging = MAP_FAILED;
    input = output = engine = -1;
}

static int submit(const framebuffer *fb, viewport dst, const void *src,
                  int sw, int sh, int bytes)
{
    if (sync_dma(input, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE)) return -1;
    memcpy(staging, src, (size_t)sw * sh * bytes);
    if (sync_dma(input, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE)) return -1;
    t113_blit blit = g2d_request(fb, output, page_x, page_y, dst, input, sw, sh, bytes);
    return ioctl(engine, T113_BITBLT, &blit);
}

// Some BSPs return success when the mixer is compiled out. Verify scaling
// and channel order once, before the first display_begin clears the panel.
static int probe(const framebuffer *fb)
{
    uint32_t test[32 * 32];
    for (int i = 0; i < 32 * 32; ++i)
        test[i] = (i % 32 < 16) ? 0xffff0000u : 0xff0000ffu;
    if (submit(fb, (viewport){0, 0, 64, 64}, test, 32, 32, 4)) return -1;
    if (sync_dma(output, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ)) return -1;
    const uint8_t *line = fb->base + fb->stride * 48;
    uint32_t left = pixel_rgb(line + 12 * fb->bytes, fb->bytes);
    uint32_t right = pixel_rgb(line + 52 * fb->bytes, fb->bytes);
    if (sync_dma(output, DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ)) return -1;
    if (fb->bgr) {
        uint32_t tmp = left;
        left = right;
        right = tmp;
    }
    if ((left >> 16) < 240 || (left & 255) > 15 ||
        (right >> 16) > 15 || (right & 255) < 240) {
        errno = EIO;
        return -1;
    }
    return 0;
}

void t113_g2d_open(int fd, const framebuffer *fb, int xoffset, int yoffset)
{
    const char *setting = getenv("NDS_G2D");
    if (setting && !strcmp(setting, "0")) {
        fprintf(stderr, "T113 software scaling (NDS_G2D=0)\n");
        return;
    }
    const char *step = "framebuffer geometry";
    if (fb->stride % fb->bytes || fb->width < 64 || fb->height < 64 ||
        fb->stride / fb->bytes > 8192 || yoffset > 8192 - fb->height) {
        errno = EINVAL;
        goto fail;
    }
    step = "/dev/g2d";
    engine = open(step, O_RDWR | O_CLOEXEC);
    if (engine < 0) goto fail;
    step = "DMA heap or ION allocation";
    input = dma_alloc("/dev/dma_heap/linux,cma");
    if (input < 0) input = dma_alloc("/dev/dma_heap/reserved");
    if (input < 0) input = ion_alloc();
    if (input < 0) goto fail;
    step = "DMA mapping";
    staging = mmap(NULL, CAPACITY, PROT_READ | PROT_WRITE, MAP_SHARED, input, 0);
    if (staging == MAP_FAILED) goto fail;
    step = "fbdev DMA-BUF export";
    struct fb_export exp = {.fd = -1};
    if (ioctl(fd, EXPORT_FB, &exp)) goto fail;
    if (exp.fd < 0) {
        errno = ENOTSUP;
        goto fail;
    }
    output = exp.fd;
    off_t available = lseek(output, 0, SEEK_END);
    if (available < 0 || available < (off_t)(yoffset + fb->height) * fb->stride) {
        errno = EINVAL;
        goto fail;
    }
    page_x = xoffset;
    page_y = yoffset;
    step = "G2D scale and color probe";
    if (probe(fb)) goto fail;
    fprintf(stderr, "T113 G2D scaling active (DMA-BUF)\n");
    return;

fail:
    fprintf(stderr, "T113 software scaling (%s: %s)\n", step, strerror(errno));
    t113_g2d_close();
}

int t113_g2d_draw(const framebuffer *fb, viewport dst, const void *src,
                  int sw, int sh, int pitch, int bytes)
{
    if (engine < 0 || !src || !valid_blit(fb, dst, sw, sh, pitch, bytes) ||
        sw > 512 || sh > 384 || pitch != sw * bytes ||
        (sw == dst.w && sh == dst.h)) return 0;
    if (submit(fb, dst, src, sw, sh, bytes) == 0) return 1;
    fprintf(stderr, "T113 G2D blit failed (%s), switching to software\n", strerror(errno));
    t113_g2d_close();
    return -1;
}
