#ifndef COLECO_H
#define COLECO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// ColecoVision (1982): Z80, TMS9928A video (frame interrupt on NMI), SN76489A
// sound, 1 kB RAM, 8 kB BIOS, cartridges up to 32 kB. PAL timing (50 Hz).
// Hardware description after MAME's coleco/coleco.cpp (BSD-3-Clause).
// The BIOS is read from the pendrive: /roms/coleco.rom (8 kB).
// Controls (TVC): joystick = controller 1 (external joystick 2 =
//   controller 2), FIRE / É = left button, ACC / Á = right button,
//   0..9 = keypad, '*' key = *, '-' (= key) = #, LOCK = cartridge selector.
// -----------------------------------------------------------------------------

const char *coleco_start(uint8_t *fb0, uint8_t *fb1);
const char *coleco_load_cart(const uint8_t *rom, size_t size);
void coleco_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix);

#endif // COLECO_H
