#define _GNU_SOURCE
#include "png_enc.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

typedef int (*compress2_fn)(uint8_t *dest, unsigned long *destLen,
                            const uint8_t *source, unsigned long sourceLen, int level);

static pthread_once_t zlib_once = PTHREAD_ONCE_INIT;
static compress2_fn z_compress2 = NULL;

static uint32_t crc_table[256];
static pthread_once_t crc_once = PTHREAD_ONCE_INIT;

static void init_crc_table(void)
{
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++)
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc_table[n] = c;
    }
}

static uint32_t crc32_calc(const uint8_t *buf, size_t len)
{
    pthread_once(&crc_once, init_crc_table);
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++)
        c = crc_table[(c ^ buf[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static uint32_t adler32_calc(const uint8_t *buf, size_t len)
{
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; i++) {
        a = (a + buf[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

static void load_zlib(void)
{
    void *h = dlopen("libz.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!h) h = dlopen("libz.so", RTLD_LAZY | RTLD_LOCAL);
    if (h) {
        *(void **)&z_compress2 = dlsym(h, "compress2");
    }
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static size_t write_chunk(uint8_t *dst, size_t cap, const char type[4],
                          const uint8_t *data, size_t len)
{
    if (len + 12 > cap) return 0;
    put_be32(dst, (uint32_t)len);
    memcpy(dst + 4, type, 4);
    if (len) memcpy(dst + 8, data, len);
    uint32_t crc = crc32_calc(dst + 4, len + 4);
    put_be32(dst + 8 + len, crc);
    return len + 12;
}

/* Fallback uncompressed zlib stream (valid DEFLATE stored blocks) */
static size_t zlib_store_uncompressed(const uint8_t *src, size_t len, uint8_t *dst, size_t cap)
{
    size_t pos = 0;
    if (cap < 6) return 0;
    dst[pos++] = 0x78; /* CMF: deflate, 32K window */
    dst[pos++] = 0x01; /* FLG: no dict, check bits */

    size_t off = 0;
    while (off < len || (len == 0 && off == 0)) {
        size_t chunk = len - off;
        if (chunk > 65535) chunk = 65535;
        int is_last = (off + chunk >= len);
        if (pos + 5 + chunk + 4 > cap) return 0;
        dst[pos++] = is_last ? 0x01 : 0x00;
        dst[pos++] = (uint8_t)(chunk & 0xFF);
        dst[pos++] = (uint8_t)((chunk >> 8) & 0xFF);
        uint16_t nlen = (uint16_t)(~chunk);
        dst[pos++] = (uint8_t)(nlen & 0xFF);
        dst[pos++] = (uint8_t)((nlen >> 8) & 0xFF);
        if (chunk) memcpy(dst + pos, src + off, chunk);
        pos += chunk;
        off += chunk;
        if (len == 0) break;
    }

    uint32_t adl = adler32_calc(src, len);
    put_be32(dst + pos, adl);
    pos += 4;
    return pos;
}

size_t ekran_encode_png(const uint8_t *rgb, int w, int h, uint8_t *out_buf, size_t out_cap)
{
    if (w <= 0 || h <= 0 || !rgb || !out_buf) return 0;
    pthread_once(&zlib_once, load_zlib);

    size_t stride = (size_t)w * 3;
    size_t raw_len = (size_t)h * (stride + 1);
    uint8_t *raw = malloc(raw_len);
    if (!raw) return 0;

    /* Use Sub filter (type 1) on each row — dramatically improves zlib compression on UI screens */
    for (int y = 0; y < h; y++) {
        const uint8_t *src = rgb + (size_t)y * stride;
        uint8_t *dst = raw + (size_t)y * (stride + 1);
        dst[0] = 1; /* Sub filter */
        for (size_t i = 0; i < stride; i++) {
            uint8_t left = (i >= 3) ? src[i - 3] : 0;
            dst[1 + i] = (uint8_t)(src[i] - left);
        }
    }

    size_t zcap = raw_len + (raw_len / 1000) + 64;
    uint8_t *zbuf = malloc(zcap);
    if (!zbuf) {
        free(raw);
        return 0;
    }

    size_t zlen = 0;
    if (z_compress2) {
        unsigned long dl = (unsigned long)zcap;
        if (z_compress2(zbuf, &dl, raw, (unsigned long)raw_len, 1) == 0) {
            zlen = (size_t)dl;
        }
    }
    if (zlen == 0) {
        zlen = zlib_store_uncompressed(raw, raw_len, zbuf, zcap);
    }
    free(raw);

    if (zlen == 0 || out_cap < 8 + 25 + zlen + 12 + 12) {
        free(zbuf);
        return 0;
    }

    static const uint8_t png_sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    size_t pos = 0;
    memcpy(out_buf, png_sig, 8);
    pos += 8;

    uint8_t ihdr[13];
    put_be32(ihdr, (uint32_t)w);
    put_be32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8;  /* bit depth */
    ihdr[9] = 2;  /* RGB */
    ihdr[10] = 0; /* deflate */
    ihdr[11] = 0; /* adaptive filter */
    ihdr[12] = 0; /* non-interlaced */

    size_t c = write_chunk(out_buf + pos, out_cap - pos, "IHDR", ihdr, 13);
    if (!c) { free(zbuf); return 0; }
    pos += c;

    c = write_chunk(out_buf + pos, out_cap - pos, "IDAT", zbuf, zlen);
    free(zbuf);
    if (!c) return 0;
    pos += c;

    c = write_chunk(out_buf + pos, out_cap - pos, "IEND", NULL, 0);
    if (!c) return 0;
    pos += c;

    return pos;
}
