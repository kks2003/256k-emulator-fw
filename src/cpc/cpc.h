#ifndef CPC_H
#define CPC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Amstrad CPC 6128: Z80 4 MHz, 128 kB RAM, Gate Array (modes 0-2, 27
// colours), CRTC 6845, 8255 PPI, AY-3-8912 sound, uPD765 floppy controller
// with .DSK images (fdc765.h). Hardware after the CPCWiki documentation.
// ROMs from the pendrive: /roms/cpc6128.rom (32 kB: OS + BASIC 1.1) and
// /roms/amsdos.rom (16 kB) - the same files as in MAME / Caprice32.
// Programs: .DSK (drive A, the first program starts by itself: RUN"name)
// and .SNA snapshots from the USB Commander (LOCK).
// The 320 / 640 pixel wide CPC picture is scaled to the 256 pixel overlay
// (mode 0 and 1 games look fine, 80-column mode 2 text is hard to read);
// the 27 colours are shown with the nearest of the TVC's 16.
// Controls (TVC): keys by label, joystick = CPC joystick 1 and the cursor
// keys, FIRE / É = fire 1, ACC / Á = fire 2, ALT = COPY, LOCK = Commander.
// -----------------------------------------------------------------------------

const char *cpc_start(uint8_t *fb0, uint8_t *fb1);
const char *cpc_insert_disk(uint8_t *dsk, size_t size);       // dsk must stay valid (PSRAM)
const char *cpc_insert_tape(const uint8_t *cdt, size_t size);   // .CDT (TZX format), must stay valid
const char *cpc_load_sna(const uint8_t *sna, size_t size);
void cpc_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix);

#endif // CPC_H
