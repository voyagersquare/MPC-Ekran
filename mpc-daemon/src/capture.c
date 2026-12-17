#define _GNU_SOURCE
#include "capture.h"
#include "drm_min.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define NMAPS 4
#define REMAP_NS 2000000000LL

struct fbmap {
    uint32_t fb_id;
    uint32_t w, h, pitch, fmt;
    uint8_t *base;
    size_t len, off;
};

static pthread_mutex_t cap_mtx = PTHREAD_MUTEX_INITIALIZER;
static int drm_fd = -1;
static uint32_t crtc_id = 0;
static struct fbmap maps[NMAPS];
static int nmaps = 0;
static long long mapped_at = 0;
static uint8_t *row_buf = NULL;
static size_t row_cap = 0;
static char last_status[128] = "initializing";

static long long now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static uint64_t fnv1a_64(const uint8_t *data, size_t len)
{
    uint64_t h = 14695981039346656037ULL;
    /* Sample 8 bytes at a time for speed */
    size_t i = 0;
    for (; i + 8 <= len; i += 8) {
        uint64_t v;
        memcpy(&v, data + i, 8);
        h ^= v;
        h *= 1099511628211ULL;
    }
    for (; i < len; i++) {
        h ^= data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static void unmap_all(void)
{
    for (int i = 0; i < nmaps; i++) {
        if (maps[i].base && maps[i].base != MAP_FAILED)
            munmap(maps[i].base, maps[i].len);
    }
    nmaps = 0;
}

static int bpp_for_fmt(uint32_t fmt)
{
    switch (fmt) {
    case FMT_XRGB8888:
    case FMT_ARGB8888:
    case FMT_XBGR8888:
    case FMT_ABGR8888:
        return 4;
    case FMT_RGB565:
        return 2;
    default:
        return 0;
    }
}

static uint32_t find_connected_crtc(int fd)
{
    struct drm_mode_card_res res;
    memset(&res, 0, sizeof(res));
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) != 0 || !res.count_connectors)
        return 0;

    uint32_t cids[16];
    uint32_t n = res.count_connectors < 16 ? res.count_connectors : 16;
    memset(&res, 0, sizeof(res));
    res.count_connectors = n;
    res.connector_id_ptr = (uint64_t)(uintptr_t)cids;
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) != 0)
        return 0;
    if (res.count_connectors < n) n = res.count_connectors;

    for (uint32_t i = 0; i < n; i++) {
        struct drm_mode_get_connector c;
        memset(&c, 0, sizeof(c));
        c.connector_id = cids[i];
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) != 0)
            continue;
        if (c.connection != DRM_MODE_CONNECTED || !c.encoder_id)
            continue;
        struct drm_mode_get_encoder e;
        memset(&e, 0, sizeof(e));
        e.encoder_id = c.encoder_id;
        if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &e) != 0)
            continue;
        if (e.crtc_id)
            return e.crtc_id;
    }
    return 0;
}

static int open_drm_display(void)
{
    for (int i = 0; i < 8; i++) {
        char path[32];
        snprintf(path, sizeof(path), "/dev/dri/card%d", i);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;

        /* Never hold DRM master so stock MPC Sample keeps full control of the display */
        ioctl(fd, DRM_IOCTL_DROP_MASTER, 0);

        struct drm_mode_card_res res;
        memset(&res, 0, sizeof(res));
        if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) == 0 && res.count_crtcs) {
            uint32_t crtcs[32];
            uint32_t n = res.count_crtcs < 32 ? res.count_crtcs : 32;
            memset(&res, 0, sizeof(res));
            res.count_crtcs = n;
            res.crtc_id_ptr = (uint64_t)(uintptr_t)crtcs;
            if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) == 0) {
                if (res.count_crtcs < n) n = res.count_crtcs;
                uint32_t preferred = find_connected_crtc(fd);
                for (int pass = 0; pass < 2; pass++) {
                    for (uint32_t k = 0; k < n; k++) {
                        if (pass == 0 && crtcs[k] != preferred) continue;
                        struct drm_mode_crtc c;
                        memset(&c, 0, sizeof(c));
                        c.crtc_id = crtcs[k];
                        if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &c) == 0 && c.fb_id && c.mode_valid) {
                            drm_fd = fd;
                            crtc_id = crtcs[k];
                            snprintf(last_status, sizeof(last_status), "drm:%s crtc=%u", path, crtc_id);
                            return 0;
                        }
                    }
                }
            }
        }
        close(fd);
    }
    snprintf(last_status, sizeof(last_status), "no active drm display");
    return -1;
}

static int map_fb(uint32_t fb_id, struct fbmap *m)
{
    uint32_t w = 0, h = 0, pitch = 0, fmt = 0, handle = 0, off = 0;

    struct drm_mode_fb_cmd2 fb2;
    memset(&fb2, 0, sizeof(fb2));
    fb2.fb_id = fb_id;
    if (ioctl(drm_fd, DRM_IOCTL_MODE_GETFB2, &fb2) == 0 && fb2.handles[0]) {
        if ((fb2.flags & DRM_MODE_FB_MODIFIERS) && fb2.modifier[0] != 0)
            return -3;
        w = fb2.width;
        h = fb2.height;
        pitch = fb2.pitches[0];
        fmt = fb2.pixel_format;
        handle = fb2.handles[0];
        off = fb2.offsets[0];
    } else {
        struct drm_mode_fb_cmd fb1;
        memset(&fb1, 0, sizeof(fb1));
        fb1.fb_id = fb_id;
        if (ioctl(drm_fd, DRM_IOCTL_MODE_GETFB, &fb1) != 0 || !fb1.handle)
            return -2;
        w = fb1.width;
        h = fb1.height;
        pitch = fb1.pitch;
        handle = fb1.handle;
        fmt = (fb1.bpp == 16) ? FMT_RGB565 : FMT_XRGB8888;
        off = 0;
    }

    int bpp = bpp_for_fmt(fmt);
    if (!bpp || !w || !h || w > 4096 || h > 4096 || pitch < w * (uint32_t)bpp) {
        struct drm_gem_close gc = { .handle = handle, .pad = 0 };
        ioctl(drm_fd, DRM_IOCTL_GEM_CLOSE, &gc);
        return -3;
    }

    struct drm_mode_map_dumb md;
    memset(&md, 0, sizeof(md));
    md.handle = handle;
    int mr = ioctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &md);
    if (mr != 0) {
        struct drm_gem_close gc = { .handle = handle, .pad = 0 };
        ioctl(drm_fd, DRM_IOCTL_GEM_CLOSE, &gc);
        return -4;
    }

    size_t len = (size_t)off + (size_t)pitch * h;
    void *p = mmap(NULL, len, PROT_READ, MAP_SHARED, drm_fd, (off_t)md.offset);
    struct drm_gem_close gc = { .handle = handle, .pad = 0 };
    ioctl(drm_fd, DRM_IOCTL_GEM_CLOSE, &gc);
    if (p == MAP_FAILED)
        return -4;

    m->fb_id = fb_id;
    m->w = w;
    m->h = h;
    m->pitch = pitch;
    m->fmt = fmt;
    m->base = (uint8_t *)p;
    m->len = len;
    m->off = off;
    return 0;
}

static int current_fb(struct fbmap **out)
{
    long long now = now_ns();
    if (drm_fd < 0) {
        if (open_drm_display() != 0)
            return -1;
        mapped_at = now;
    }

    if (now - mapped_at > REMAP_NS) {
        unmap_all();
        mapped_at = now;
    }

    struct drm_mode_crtc c;
    memset(&c, 0, sizeof(c));
    c.crtc_id = crtc_id;
    if (ioctl(drm_fd, DRM_IOCTL_MODE_GETCRTC, &c) != 0 || !c.fb_id || !c.mode_valid) {
        unmap_all();
        close(drm_fd);
        drm_fd = -1;
        if (open_drm_display() != 0)
            return -1;
        memset(&c, 0, sizeof(c));
        c.crtc_id = crtc_id;
        if (ioctl(drm_fd, DRM_IOCTL_MODE_GETCRTC, &c) != 0 || !c.fb_id)
            return -6;
    }

    for (int i = 0; i < nmaps; i++) {
        if (maps[i].fb_id == c.fb_id) {
            *out = &maps[i];
            return 0;
        }
    }

    if (nmaps >= NMAPS) unmap_all();
    int r = map_fb(c.fb_id, &maps[nmaps]);
    if (r != 0) {
        snprintf(last_status, sizeof(last_status), "map_fb err %d (fb=%u)", r, c.fb_id);
        return r;
    }
    *out = &maps[nmaps++];
    snprintf(last_status, sizeof(last_status), "drm ok %ux%u", (*out)->w, (*out)->h);
    return 0;
}

static int capture_demo_pattern(uint8_t *out_rgb, size_t out_cap, int *out_w, int *out_h, uint64_t *out_hash)
{
    const int w = 320, h = 240;
    if ((size_t)w * h * 3 > out_cap) return -5;
    long long tick = now_ns() / 250000000LL; /* 4 Hz animated waveform */
    int bar_x = (int)((tick * 12) % 280) + 20;

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint8_t r = 18, g = 20, b = 26;
            /* Top soft-key bar (B1/B2/B3 labels) */
            if (y < 28) {
                r = 34; g = 37; b = 46;
                if (x == 106 || x == 213) { r = 70; g = 75; b = 90; }
                if (y == 27) { r = 225; g = 45; b = 60; }
            } else if (y > 205) {
                /* Bottom K1/K2/K3 status strip */
                r = 28; g = 30; b = 38;
                if (y == 206) { r = 65; g = 70; b = 85; }
            } else {
                /* Simulated sample waveform */
                int dy = y - 118;
                if (dy < 0) dy = -dy;
                int amp = ((x * 13 + (int)tick * 7) % 47) + ((x % 29) < 14 ? 18 : 6);
                if (dy < amp && x > 14 && x < 306) {
                    r = 235; g = 55; b = 70;
                }
                if (x == bar_x || x == bar_x + 1) {
                    r = 255; g = 220; b = 90;
                }
            }
            size_t idx = ((size_t)y * w + x) * 3;
            out_rgb[idx] = r;
            out_rgb[idx + 1] = g;
            out_rgb[idx + 2] = b;
        }
    }
    *out_w = w;
    *out_h = h;
    if (out_hash) *out_hash = fnv1a_64(out_rgb, (size_t)w * h * 3);
    snprintf(last_status, sizeof(last_status), "demo 320x240");
    return 0;
}

int ekran_cap_frame(uint8_t *out_rgb, size_t out_cap, int *out_w, int *out_h, uint64_t *out_hash)
{
    const char *demo = getenv("MPC_EKRAN_DEMO");
    if (demo && demo[0] == '1') {
        return capture_demo_pattern(out_rgb, out_cap, out_w, out_h, out_hash);
    }

    pthread_mutex_lock(&cap_mtx);
    struct fbmap *m = NULL;
    int r = current_fb(&m);
    if (r != 0) {
        pthread_mutex_unlock(&cap_mtx);
        return r;
    }

    int W = (int)m->w;
    int H = (int)m->h;
    int bpp = bpp_for_fmt(m->fmt);
    if ((size_t)W * H * 3 > out_cap) {
        pthread_mutex_unlock(&cap_mtx);
        return -5;
    }

    size_t need = (size_t)W * (size_t)bpp;
    if (row_cap < need) {
        uint8_t *nr = realloc(row_buf, need);
        if (!nr) {
            pthread_mutex_unlock(&cap_mtx);
            return -5;
        }
        row_buf = nr;
        row_cap = need;
    }

    for (int y = 0; y < H; y++) {
        memcpy(row_buf, m->base + m->off + (size_t)y * m->pitch, need);
        const uint8_t *s = row_buf;
        uint8_t *d = out_rgb + (size_t)y * W * 3;
        switch (m->fmt) {
        case FMT_XRGB8888:
        case FMT_ARGB8888:
            for (int x = 0; x < W; x++, s += 4, d += 3) {
                d[0] = s[2];
                d[1] = s[1];
                d[2] = s[0];
            }
            break;
        case FMT_XBGR8888:
        case FMT_ABGR8888:
            for (int x = 0; x < W; x++, s += 4, d += 3) {
                d[0] = s[0];
                d[1] = s[1];
                d[2] = s[2];
            }
            break;
        default: /* RGB565 */
            for (int x = 0; x < W; x++, s += 2, d += 3) {
                unsigned v = (unsigned)s[0] | ((unsigned)s[1] << 8);
                d[0] = (uint8_t)(((v >> 11) & 31) * 255 / 31);
                d[1] = (uint8_t)(((v >> 5) & 63) * 255 / 63);
                d[2] = (uint8_t)((v & 31) * 255 / 31);
            }
            break;
        }
    }

    pthread_mutex_unlock(&cap_mtx);

    *out_w = W;
    *out_h = H;
    if (out_hash) *out_hash = fnv1a_64(out_rgb, (size_t)W * H * 3);
    return 0;
}

void ekran_cap_close(void)
{
    pthread_mutex_lock(&cap_mtx);
    unmap_all();
    if (drm_fd >= 0) {
        close(drm_fd);
        drm_fd = -1;
    }
    free(row_buf);
    row_buf = NULL;
    row_cap = 0;
    pthread_mutex_unlock(&cap_mtx);
}

const char *ekran_cap_status(void)
{
    return last_status;
}
