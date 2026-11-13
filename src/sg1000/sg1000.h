#ifndef SG1000_H
#define SG1000_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Sega SG-1000 (1983): Z80, TMS9918A video, SN76489 sound, 1 kB RAM,
// cartridges up to 48 kB. Emulated with PAL timing (50 Hz, as the European
// machines and the TVC).
// I/O: 0x40-0x7F SN76489, 0x80-0xBF VDP (even: data, odd: control),
//      0xC0-0xFF joypads (even: 0xDC, odd: 0xDD). PAUSE = NMI.
// Controls (TVC): joystick (built-in / external 2) = pad 1 / 2,
//   FIRE / É = button 1, ACC / Á = button 2, RETURN = PAUSE,
//   LOCK = cartridge selector (USB Commander, .sg files).
// -----------------------------------------------------------------------------

const char *sg1000_start(uint8_t *fb0, uint8_t *fb1);   // starts the loaded cartridge (if any)
bool sg1000_has_cart(void);
const char *sg1000_load_cart(const uint8_t *rom, size_t size);
void sg1000_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix);

#endif // SG1000_H
