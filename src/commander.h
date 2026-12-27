#ifndef COMMANDER_H
#define COMMANDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "spectrum.h"

#ifdef __cplusplus
extern "C" {
#endif

void commander_init(void);
// 4 kB RAM buffer for copying between the pendrive and PSRAM (Core 0 only; its
// contents are lost at the next file operation)
uint8_t *commander_bounce_buffer(size_t *size);
bool commander_is_active(void);
void commander_open(void);
void commander_close(void);
void commander_toggle(void);

// What the Commander lists and loads
#define COMMANDER_MODE_SPECTRUM 0 // .SNA / .Z80 snapshots
#define COMMANDER_MODE_GAMEBOY  1 // .GB / .GBC ROMs (into PSRAM)
#define COMMANDER_MODE_PRIMO    2 // .PTP tapes (into PSRAM) / .PP quickload
#define COMMANDER_MODE_HT1080Z  3 // .CAS tapes (into PSRAM) / .CMD programs
#define COMMANDER_MODE_SG1000   4 // .SG cartridges
#define COMMANDER_MODE_COLECO   5 // .COL cartridges
#define COMMANDER_MODE_MSX      6 // .ROM / .MX1 cartridges (kept in PSRAM)
#define COMMANDER_MODE_SMS      7 // .SMS cartridges (kept in PSRAM)
#define COMMANDER_MODE_GG       8 // .GG cartridges (kept in PSRAM)
#define COMMANDER_MODE_JUPACE   9 // Jupiter Ace .TAP tapes (into PSRAM)
#define COMMANDER_MODE_CPC      10 // Amstrad CPC .DSK disks / .SNA snapshots
#define COMMANDER_MODE_NES      11 // .NES cartridges (kept in PSRAM)
#define COMMANDER_MODE_A2600    12 // Atari 2600 .A26 / .BIN cartridges
#define COMMANDER_MODE_ZX81     13 // Sinclair ZX81 .P programs
#define COMMANDER_MODE_VTDOS    14 // .DSK / .IMG disks for VT-DOS (hbf/disk_mode.h)
#define COMMANDER_MODE_UPM      15 // .DSK / .IMG disks for UPM
#define COMMANDER_MODE_COUNT    16
void commander_open_mode(int mode);
int commander_mode(void);

// Show a message on the Commander's status line (after commander_open_mode)
void commander_set_status(const char *msg);

// The Spectrum was started again: its saves are no longer named after the last file
void commander_forget_title(void);

void commander_update(spectrum_t *spec, const uint8_t *tvc_matrix);
void commander_render(uint8_t *framebuffer);

#ifdef __cplusplus
}
#endif

#endif // COMMANDER_H
