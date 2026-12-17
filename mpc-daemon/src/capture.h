#ifndef MPC_EKRAN_CAPTURE_H
#define MPC_EKRAN_CAPTURE_H

#include <stddef.h>
#include <stdint.h>

/*
 * Captures the current MPC Sample screen into an RGB24 buffer (out, size >= w*h*3).
 * Returns 0 on success, negative error code on failure.
 * Also supports MPC_EKRAN_FAKE_FB="path,w,h" or built-in test pattern when MPC_EKRAN_DEMO=1.
 */
int ekran_cap_frame(uint8_t *out_rgb, size_t out_cap, int *out_w, int *out_h, uint64_t *out_hash);
void ekran_cap_close(void);
const char *ekran_cap_status(void);

#endif
