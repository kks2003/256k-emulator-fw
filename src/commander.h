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

void commander_update(spectrum_t *spec, const uint8_t *tvc_matrix);
void commander_render(uint8_t *framebuffer);

#ifdef __cplusplus
}
#endif

#endif // COMMANDER_H
