#ifndef MSX_H
#define MSX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// MSX1 (European, 50 Hz) with the free C-BIOS (lib/cbios, BSD-style license):
// Z80 at 3.58 MHz, TMS9929A video, AY-3-8910 (YM2149) sound, 64 kB RAM.
// Slots: 0 = C-BIOS (main ROM 0x0000-0x7FFF, logo ROM 0x8000-0xBFFF),
//        1 = cartridge, 2 = empty, 3 = RAM (as openMSX's C-BIOS_MSX1_EU).
// I/O: 0x98/0x99 VDP, 0xA0-0xA2 PSG, 0xA8-0xAB PPI (slots, keyboard).
// Cartridges (.rom / .mx1, up to 512 kB, kept in PSRAM): plain 8-64 kB ROMs
// and the Konami, Konami SCC (without SCC sound), ASCII8 and ASCII16
// MegaROM mappers (guessed from the ROM code, as openMSX does).
// C-BIOS has no BASIC: it starts the cartridge in slot 1.
// Controls (TVC): keys by label, DEL = BS, ALT = GRAPH, Ö Ü Ó Ő Ú = F1..F5;
// joystick = MSX joystick 1 (external TVC joystick = 2) and cursor keys,
// FIRE / É = trigger A (and SPACE), ACC / Á = trigger B, LOCK = cartridges.
// -----------------------------------------------------------------------------

const char *msx_start(uint8_t *fb0, uint8_t *fb1);
const char *msx_load_cart(const uint8_t *rom, size_t size);  // rom must stay valid (PSRAM)
void msx_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix);

#endif // MSX_H
