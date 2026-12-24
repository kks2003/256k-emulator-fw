#ifndef NES_H
#define NES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Nintendo Entertainment System (NTSC): 6502 at 1.79 MHz with every bus cycle
// counted (nes_cpu.c), 2C02 picture processor drawn line by line, split where
// a register is written in the middle of a line (nes_ppu.c), the five sound
// channels (nes_apu.c) and the common cartridge boards (nes_mapper.c).
// After the documents of the nesdev wiki.
//
// Cartridges (.nes, iNES format) stay in PSRAM; small ones are copied into the
// machine RAM. Battery RAM is kept in a .sav file (cartsave.h).
// The 64 colours are shown with the TVC's 16. The console runs at its own
// 60 Hz: the sound sets the pace, as with the Game Boy.
//
// Controls (TVC): built-in / external 2 joystick = pad 1 / 2,
//   FIRE, É, X = A   ACC, Á, Z = B   RETURN = START   SPACE, Ű = SELECT
//   LOCK = cartridge selector (USB Commander)
// -----------------------------------------------------------------------------

uint8_t *nes_rom_buffer(size_t *max_size);      // where the .nes file has to be loaded
const char *nes_load_cart(size_t size);         // NULL or an error text
const char *nes_start(uint8_t *fb0, uint8_t *fb1); // reset with the loaded cartridge
void nes_eject(void);
uint8_t *nes_battery_ram(size_t *size);         // NULL if the cartridge has none
void nes_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix);

#endif // NES_H
