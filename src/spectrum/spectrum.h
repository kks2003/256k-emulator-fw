#ifndef SPECTRUM_H
#define SPECTRUM_H

#include "z80bus.h"
#include "z80emu.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CYCLES_PER_FRAME        69888 // 3.5 MHz / 50 Hz
#define AUDIO_SAMPLES_PER_FRAME 882   // 44.1 kHz / 50 Hz

typedef struct spectrum_s {
    // Z80 bus (memory page tables + I/O callbacks): must be the first member,
    // the spectrum_t pointer is the z80emu context (see z80bus.h)
    z80_bus_t bus;

    // 64 KB memory (0x0000-0x3FFF: ROM, 0x4000-0xFFFF: RAM), points into the
    // machine RAM shared by all emulators (emu_mem.h): only one runs at a time
    uint8_t *memory;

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

    // Output framebuffer pointer (TVC overlay format: 256x240, 128 bytes/line)
    uint8_t *framebuffer;
} spectrum_t;

void spectrum_init(spectrum_t *spec, uint8_t *framebuffer);
void spectrum_reset(spectrum_t *spec);
void spectrum_step_frame(spectrum_t *spec);

uint8_t spec_in_byte(spectrum_t *spec, uint16_t port);
void spec_out_byte(spectrum_t *spec, uint16_t port, uint8_t val, int cycles);

// Update keyboard state from TVC matrix (10 rows)
void spectrum_update_tvc_keyboard(spectrum_t *spec, const uint8_t *matrix);

// Load snapshots
bool spectrum_load_sna(spectrum_t *spec, const uint8_t *sna_data, size_t size);

// Load a 48K .Z80 snapshot (v1, v2, v3; compressed or not).
// Returns NULL on success, otherwise a short (<= 28 char) error text.
const char *spectrum_load_z80(spectrum_t *spec, const uint8_t *data, size_t size);

#ifdef __cplusplus
}
#endif

#endif // SPECTRUM_H
