#ifndef GAMEBOY_H
#define GAMEBOY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Nintendo Game Boy (DMG) emulation with Peanut-GB (lib/peanut-gb, MIT) and
// its companion sound emulator minigb_apu (lib/minigb_apu, MIT)
// -----------------------------------------------------------------------------
// The cartridge ROM is loaded from the USB pendrive (USB Commander, .gb/.gbc)
// into the card's 8 MB PSRAM and read through the cached XIP window. Cartridge
// RAM lives in PSRAM too; battery RAM is kept in a .sav file (cartsave.h).
//
// Screen: 160x144 in the middle of the 256x240 TVC overlay, 4 grey shades.
// Controls (TVC):
//   joystick / cursor   D-pad
//   FIRE, É, X          A
//   ACC, Á, Z           B
//   RETURN              START
//   SPACE, Ű            SELECT
//   LOCK                ROM selector (USB Commander)
//   ALT + ESC           back to the TVC menu (handled by the Z80 bridge)

// PSRAM detection; call once at boot (on Core 0, after the system clock is set).
bool gameboy_init_hw(void);
bool gameboy_psram_ok(void);

// Load buffer for the ROM image (in PSRAM) and its maximum size.
uint8_t *gameboy_rom_buffer(size_t *max_size);

// Start the ROM that was copied to gameboy_rom_buffer().
// Returns NULL on success, otherwise a short error text (<= 28 chars).
const char *gameboy_start(size_t rom_size);
void gameboy_eject(void);
bool gameboy_has_rom(void);

// The loaded cartridge's battery-backed RAM; NULL if it has none.
uint8_t *gameboy_battery_ram(size_t *size);

// Continue the loaded game; restarts it if its state was overwritten by
// another machine. Returns NULL or an error text.
const char *gameboy_resume(void);

// Run the emulation for one 50 Hz TVC frame: draw into fb (256x240 4bpp) and
// render the sound into audio_buf (882 samples of (L << 16) | R, 8-bit PWM).
void gameboy_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix);

// Fill fb with the static Game Boy screen border.
void gameboy_draw_border(uint8_t *fb);

#endif // GAMEBOY_H
