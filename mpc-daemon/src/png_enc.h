#ifndef MPC_EKRAN_PNG_ENC_H
#define MPC_EKRAN_PNG_ENC_H

#include <stddef.h>
#include <stdint.h>

/*
 * Encodes an RGB24 image (w x h) into a valid PNG in out_buf.
 * Dynamically loads libz.so.1 for fast level-1 compression when available,
 * and falls back cleanly to uncompressed DEFLATE blocks if libz is absent.
 * Returns encoded byte length, or 0 on error.
 */
size_t ekran_encode_png(const uint8_t *rgb, int w, int h, uint8_t *out_buf, size_t out_cap);

#endif
