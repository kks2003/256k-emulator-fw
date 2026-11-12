#ifndef PRIMO_H
#define PRIMO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Microkey Primo A-64 / B-64 (Hungarian, 1984): U880 (Z80) at 2.5 MHz,
// 16 kB ROM + 48 kB RAM, 256x192 monochrome screen, 1-bit speaker, tape.
// Hardware description after MAME's microkey/primo.cpp (BSD-3-Clause).
//
// The 16 kB system ROM is read from the pendrive: /roms/primo.rom
// (also accepted: primob64.rom, primoa64.rom).
// Programs: .ptp tape images and .pri files (converted to a tape) are played
// into the tape input (type LOAD on the Primo); .pp files start immediately.
// -----------------------------------------------------------------------------

// Start (or restart) the machine. Returns NULL or a short error text.
const char *primo_start(uint8_t *fb0, uint8_t *fb1);
bool primo_is_ready(void);

// One 50 Hz TVC frame: emulate, draw into fb, render audio into audio_buf
// (882 stereo samples, may be NULL).
void primo_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix);

// Program loading (called by the USB Commander). Return NULL or error text.
const char *primo_insert_tape(const uint8_t *ptp, size_t size); // data stays valid (PSRAM)
const char *primo_quickload(const uint8_t *pp, size_t size);

// Convert a .PRI (.PRG) file to a .PTP tape image (out: up to out_max bytes).
// name: Primo file name stored on the tape (max 16 characters).
const char *primo_pri_to_ptp(const uint8_t *pri, size_t size, const char *name,
                             uint8_t *out, size_t out_max, size_t *out_size);

#endif // PRIMO_H
