#ifndef COMMANDER_H
#define COMMANDER_H

#include <stdbool.h>
#include <stdint.h>
#include "spectrum.h"

#ifdef __cplusplus
extern "C" {
#endif

void commander_init(void);
bool commander_is_active(void);
void commander_open(void);
void commander_close(void);
void commander_toggle(void);

// What the Commander lists and loads
#define COMMANDER_MODE_SPECTRUM 0 // .SNA / .Z80 snapshots
#define COMMANDER_MODE_GAMEBOY  1 // .GB / .GBC ROMs (into PSRAM)
#define COMMANDER_MODE_COUNT    2
void commander_open_mode(int mode);
int commander_mode(void);

void commander_update(spectrum_t *spec, const uint8_t *tvc_matrix);
void commander_render(uint8_t *framebuffer);

#ifdef __cplusplus
}
#endif

#endif // COMMANDER_H
