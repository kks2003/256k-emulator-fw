#ifndef SPECTRUM_H
#define SPECTRUM_H

#include "z80emu.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct spectrum_s {
    // 64 KB memory at offset 0 (0x0000-0x3FFF: ROM, 0x4000-0xFFFF: RAM)
    uint8_t memory[65536];

    // Z80 CPU state
    Z80_STATE state;

    uint8_t border_color;
    uint8_t beeper_out;
    uint8_t ear_in;

    // Spectrum keyboard half-row states (bits 0..4: 0 = pressed, 1 = released)
    uint8_t kbd_rows[8];

    // TVC raw keyboard matrix state (10 rows, active high)
    uint8_t tvc_rows[10];

    // Kempston Joystick state (Port 0x1F: D0=R, D1=L, D2=D, D3=U, D4=Fire)
    uint8_t kempston_joy;

    // Video timing and flash state
    uint32_t frame_count;
    bool flash_state;
    bool ins_key_latched;

    // Output framebuffer pointer (TVC overlay format: 256x240, 128 bytes/line)
    uint8_t *framebuffer;
} spectrum_t;

void spectrum_init(spectrum_t *spec, uint8_t *framebuffer);
void spectrum_reset(spectrum_t *spec);
void spectrum_step_frame(spectrum_t *spec);

// Update keyboard state from TVC matrix
void spectrum_update_tvc_keyboard(spectrum_t *spec, uint8_t row_idx, uint8_t row_data);

// Load .SNA snapshot (48K)
bool spectrum_load_sna(spectrum_t *spec, const uint8_t *sna_data, size_t size);

#ifdef __cplusplus
}
#endif

#endif // SPECTRUM_H
