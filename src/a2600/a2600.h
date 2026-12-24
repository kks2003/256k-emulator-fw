#ifndef A2600_H
#define A2600_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Atari 2600 (VCS): 6507 (m6502.c), TIA picture and sound with the counters of
// the real chip (tia.c), RIOT timer and ports, cartridge banks (a2600_cart.c).
//
// Cartridges: .A26 / .BIN up to 64 kB, the board is recognised from the size
// and the code. The 128 colours are shown with the TVC's 16, the 160 pixels of
// a line stretched to 256. NTSC and PAL are told apart by the number of lines;
// the sound sets the pace.
//
// Controls (TVC): built-in / external 2 joystick; FIRE, É, X = button
//   RETURN = RESET (start), SPACE, Ű = SELECT, 1 / 2 = difficulty of player
//   1 / 2, 3 = colour / black and white, P = joystick <-> paddles
//   LOCK = cartridge selector (USB Commander)
// -----------------------------------------------------------------------------

const char *a2600_load_cart(const uint8_t *file, size_t size);  // NULL or an error text
const char *a2600_start(uint8_t *fb0, uint8_t *fb1);
void a2600_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix);

#endif // A2600_H
