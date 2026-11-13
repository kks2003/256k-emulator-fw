#ifndef JUPACE_H
#define JUPACE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Jupiter Ace (Jupiter Cantab, 1982): Z80 3.25 MHz, Forth in an 8 kB ROM,
// 32x24 character screen with a redefinable character set (128 characters,
// bit 7 = inverse), 1-bit buzzer, 50 Hz interrupt. Emulated with 51 kB of RAM
// (3 kB built in + 48 kB expansion). Hardware after MAME's cantab/jupace.cpp
// (BSD-3-Clause); the tape signal after MAME's formats/ace_tap.cpp.
// ROM: /roms/jupace.rom (8 kB, rom-a.z1 + rom-b.z2) on the pendrive.
// Programs: .TAP tapes from the USB Commander (LOCK); then type LOAD name (or
//   0 0 BLOAD name) on the Ace - the tape runs only while the Ace reads it,
//   with 8x speed.
// Keys by label (Spectrum-like layout), SHIFT = SHIFT, ALT = SYMBOL SHIFT,
// DEL = DELETE, joystick = cursor keys (SHIFT + 5/6/7/8), FIRE / É = SPACE.
// -----------------------------------------------------------------------------

const char *jupace_start(uint8_t *fb0, uint8_t *fb1);
const char *jupace_insert_tape(const uint8_t *tap, size_t size);   // tap must stay valid
void jupace_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix);

#endif // JUPACE_H
