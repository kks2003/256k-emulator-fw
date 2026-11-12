#ifndef HT1080Z_H
#define HT1080Z_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// HT-1080Z (Hiradastechnika Szovetkezet, 1983): a TRS-80 Model I / System-80
// compatible school computer. Z80 at 1.77 MHz, Level II BASIC, 48 kB RAM,
// 64x16 (or 32x16) text with 2x3 block graphics, 500 baud tape.
// Hardware description after MAME's trs/trs80.cpp (BSD-3-Clause).
//
// ROMs from the pendrive (/roms):
//   ht1080z.rom      14 kB: 3001+3002+3003 (0x0000-0x2FFF) + z13 (0x3000-0x37FF)
//   ht1080z_chr.rom   2 kB: character generator (optional; without it the
//                           Spectrum font is used)
// The 384-pixel wide screen is shown with 4-pixel character cells (64
// columns = 256 pixels); in 32-column mode with 8-pixel cells.
// Programs: .cas tapes (type CLOAD or SYSTEM on the HT; the tape runs with
// the cassette motor) and .cmd machine code files (start immediately).
// -----------------------------------------------------------------------------

const char *ht1080z_start(uint8_t *fb0, uint8_t *fb1);
bool ht1080z_is_ready(void);
void ht1080z_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix);

const char *ht1080z_insert_tape(const uint8_t *cas, size_t size); // data stays valid (PSRAM)
const char *ht1080z_load_cmd(const uint8_t *cmd, size_t size);

#endif // HT1080Z_H
