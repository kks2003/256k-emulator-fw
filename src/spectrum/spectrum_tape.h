#ifndef SPECTRUM_TAPE_H
#define SPECTRUM_TAPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// ZX Spectrum tape: .TAP and .TZX images played as the EAR signal (pulse
// lengths in 3.5 MHz T-states, as in the TZX specification 1.20), so turbo
// and custom loaders work too. TZX blocks: 10 11 12 13 14 20 21 22 24 25 2A
// and the information blocks; 15, 18, 19 (direct / CSW / generalized data)
// are skipped.
// The tape time only advances while the tape plays (spectrum.c starts it
// when the CPU polls the EAR bit in a loop, i.e. a loader is running).
// -----------------------------------------------------------------------------

const char *zxtape_insert(const uint8_t *data, size_t size, bool tzx);
void zxtape_eject(void);
// Silence before the first block (T-states); call right after zxtape_insert()
void zxtape_lead_in(uint32_t t);
bool zxtape_loaded(void);
bool zxtape_finished(void);

// Advance the tape to `t` (T-states of tape time) and return the EAR level
uint8_t zxtape_level_at(uint32_t t);

#endif // SPECTRUM_TAPE_H
