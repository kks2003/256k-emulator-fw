#ifndef ZX81_H
#define ZX81_H

#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Sinclair ZX81 (50 Hz): Z80A at 3.25 MHz and the ULA's logic. As in the real
// machine the picture is made by the processor itself: it "executes" the
// screen above 0x8000 and the ULA turns the bytes into characters, so FAST and
// SLOW mode and the software high resolution modes come out by themselves.
//
// ROM (pendrive, /roms/): zx81.rom, 8 kB. RAM: 16 kB at 0x4000 (with 8 kB more
// at 0x2000 for user characters and 16 kB at 0x8000 for data). ZonX-81 sound.
//
// Programs: .P / .81 / .P81 files. The machine restarts and types LOAD "" itself;
// the ROM's tape routine is served from the file at once.
//
// Keys (TVC): letters, digits by label; RETURN = NEW LINE, DEL = RUBOUT, '.' and
//   ',', SHIFT = SHIFT; Á = GRAPHICS, Ű = FUNCTION
//   joystick = 5 6 7 8, FIRE / É = 0; LOCK = program selector (USB Commander)
// -----------------------------------------------------------------------------

const char *zx81_start(uint8_t *fb0, uint8_t *fb1);             // NULL or an error text
const char *zx81_load(const uint8_t *file, size_t size, const char *name);
void zx81_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix);

#endif // ZX81_H
