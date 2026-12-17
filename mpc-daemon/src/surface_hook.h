#ifndef MPC_EKRAN_SURFACE_HOOK_H
#define MPC_EKRAN_SURFACE_HOOK_H

#include <stdint.h>

/* Enable/disable active MIDI hooking (called once inside MPC Sample process) */
void ekran_surface_enable(void);

/* Queue a 3-byte MIDI message into MPC Sample's Control Surface input stream.
 * Returns 0 on success, -1 if not hooked (or queue full).
 * In demo mode (MPC_EKRAN_DEMO=1), records the event and returns 0. */
int ekran_surface_inject(const uint8_t msg[3]);

/* High-level helpers for MPC Sample controls */
int ekran_ctrl_button(const char *id, int pressed); /* b1, b2, b3, enc */
int ekran_ctrl_encoder(int delta);                  /* +N clockwise, -N counter-clockwise */
int ekran_ctrl_cc(const char *id, int value);       /* k1, k2, k3, fader (0..127) */

/* Diagnostics & state */
int ekran_surface_is_hooked(void);
const char *ekran_surface_mode(void);
unsigned long ekran_surface_injected_count(void);
void ekran_surface_get_cc_state(int *k1, int *k2, int *k3, int *fader);

#endif
