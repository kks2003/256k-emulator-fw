#ifndef SPECTRUM_H
#define SPECTRUM_H

#include "z80bus.h"
#include "ay8912.h"
#include "z80emu.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CYCLES_PER_FRAME        69888 // 48K: 3.5 MHz / 50 Hz
#define CYCLES_PER_FRAME_128    70908 // 128K: 3.5469 MHz, 228 x 311 T-states
#define SPECTRUM128_AY_CLOCK    1773450 // 17.7345 MHz / 10

typedef enum { SPECTRUM_48K = 0, SPECTRUM_128K } spectrum_model_t;
#define AUDIO_SAMPLES_PER_FRAME 882   // 44.1 kHz / 50 Hz

typedef struct spectrum_s {
    // Z80 bus (memory page tables + I/O callbacks): must be the first member,
    // the spectrum_t pointer is the z80emu context (see z80bus.h)
    z80_bus_t bus;

    // Machine RAM shared by all emulators (emu_mem.h): only one runs at a time.
    // 48K: flat 64 kB (0x0000-0x3FFF ROM copy, 0x4000-0xFFFF RAM).
    // 128K: RAM banks 0..7 of 16 kB each; the ROMs stay in flash.
    uint8_t *memory;

    spectrum_model_t model;
    int cycles_per_frame;
    uint8_t port_7ffd;          // 128K paging: bits 0-2 RAM at 0xC000, 3 screen,
                                // 4 ROM, 5 lock
    const uint8_t *screen;      // displayed bitmap + attributes (6912 bytes)
    ay_t ay;                    // 128K sound chip
    uint16_t ay_buf[AY_SAMPLES_PER_FRAME];

    // Z80 CPU state
    Z80_STATE state;

    uint8_t border_color;
    uint8_t beeper_out;
    uint8_t ear_in;

    // Audio sample rendering state (44.1 kHz, 882 samples/frame)
    int last_beeper_cycle;
    uint32_t *audio_render_buf;

    // Spectrum keyboard half-row states (bits 0..4: 0 = pressed, 1 = released)
    uint8_t kbd_rows[8];

    // TVC raw keyboard matrix state (10 rows, active high)
    uint8_t tvc_rows[10];

    // Kempston Joystick state (Port 0x1F: D0=R, D1=L, D2=D, D3=U, D4=Fire)
    uint8_t kempston_joy;

    // Video timing and flash state
    uint32_t frame_count;
    bool flash_state;
    bool lock_key_latched;

    // Tape (spectrum_tape.h): plays while a loader polls the EAR bit
    uint32_t tape_time;         // tape time (T-states) at the start of this frame
    bool tape_playing;          // this frame
    uint32_t ear_reads;         // port 0xFE reads in this frame

    // Output framebuffer pointer (TVC overlay format: 256x240, 128 bytes/line)
    uint8_t *framebuffer;
} spectrum_t;

void spectrum_init(spectrum_t *spec, uint8_t *framebuffer);   // 48K
void spectrum_init_model(spectrum_t *spec, uint8_t *framebuffer, spectrum_model_t model);
void spectrum_reset(spectrum_t *spec);
void spectrum_step_frame(spectrum_t *spec);

uint8_t spec_in_byte(spectrum_t *spec, uint16_t port);
void spec_out_byte(spectrum_t *spec, uint16_t port, uint8_t val, int cycles);

// Update keyboard state from TVC matrix (10 rows)
void spectrum_update_tvc_keyboard(spectrum_t *spec, const uint8_t *matrix);

// Insert a .TAP / .TZX tape: resets the machine and types LOAD "" (48K) or
// chooses Tape Loader (128K). data must stay valid (PSRAM).
const char *spectrum_insert_tape(spectrum_t *spec, const uint8_t *data, size_t size, bool tzx);

// Load snapshots
bool spectrum_load_sna(spectrum_t *spec, const uint8_t *sna_data, size_t size); // 48K only

// Load a .SNA (48K: 49179 bytes, 128K: 131103 / 147487 bytes) or .Z80 (v1-v3,
// 48K or 128K) snapshot; switches the machine model as needed.
// Returns NULL on success, otherwise a short error text.
const char *spectrum_load_snapshot(spectrum_t *spec, const uint8_t *data, size_t size, bool is_sna);

// Save the running machine as a .SNA (48K or 128K format). out needs
// SPECTRUM_SNA_MAX bytes; returns the size, 0 if it cannot be saved right now
// (48K: the program counter goes to the stack, which must be in RAM).
#define SPECTRUM_SNA_MAX 147487
size_t spectrum_save_sna(const spectrum_t *spec, uint8_t *out);

// Load a 48K .Z80 snapshot (v1, v2, v3; compressed or not).
// Returns NULL on success, otherwise a short (<= 28 char) error text.
const char *spectrum_load_z80(spectrum_t *spec, const uint8_t *data, size_t size);

#ifdef __cplusplus
}
#endif

#endif // SPECTRUM_H
