#ifndef SMS_H
#define SMS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Sega Master System (European, PAL 50 Hz) and Sega Game Gear: Z80 3.55 MHz,
// mode 4 VDP (sms_vdp.h), SN76489 (Sega noise), 8 kB RAM, Sega mapper
// (0xFFFC-0xFFFF, up to 32 kB cartridge RAM) and the Codemasters mapper.
// Cartridges (.sms / .gg, up to 512 kB) stay in PSRAM. No BIOS is needed.
// The Game Gear's 4096 colours and the SMS's 64 colours are shown with the
// nearest of the TVC's 16 colours.
// Controls (TVC): joystick (built-in / external 2) = pad 1 / 2,
//   FIRE / É = button 1, ACC / Á = button 2, RETURN = PAUSE (SMS) / START (GG),
//   LOCK = cartridge selector (USB Commander).
// -----------------------------------------------------------------------------

const char *sms_start(bool game_gear, uint8_t *fb0, uint8_t *fb1); // the loaded cartridge
const char *sms_load_cart(const uint8_t *rom, size_t size, bool game_gear); // rom must stay valid
void sms_eject(void);
uint8_t *sms_battery_ram(size_t *size);   // cartridge RAM (see cartsave.h)
void sms_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix);

#endif // SMS_H
