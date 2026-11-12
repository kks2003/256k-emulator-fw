#include "spectrum.h"
#include "spectrum_ula.h"
#include "spectrum_rom.h"
#include "test_game.h"
#include <string.h>

#define CYCLES_PER_FRAME 69888 // 3.5 MHz / 50 Hz

uint8_t spec_in_byte(spectrum_t *spec, uint16_t port) {
    // Port 0xFE: Keyboard & EAR
    if ((port & 0x01) == 0) {
        uint8_t res = 0xFF;
        uint8_t high_addr = (uint8_t)(port >> 8);

        for (int r = 0; r < 8; r++) {
            if (!(high_addr & (1 << r))) {
                res &= spec->kbd_rows[r];
            }
        }

        // Bit 6: EAR in (tape)
        res = (res & 0xBF) | (spec->ear_in ? 0x40 : 0x00);
        return res;
    }

    // Kempston Joystick: Port 0x1F (A5 low or exact 0x1F)
    if ((port & 0x20) == 0 || (port & 0xFF) == 0x1F) {
        return spec->kempston_joy;
    }

    return 0xFF;
}

void spec_out_byte(spectrum_t *spec, uint16_t port, uint8_t val) {
    // Port 0xFE: Border & Beeper
    if ((port & 0x01) == 0) {
        spec->border_color = val & 0x07;
        spec->beeper_out = (val & 0x10) ? 1 : 0;
    }
}

void spectrum_init(spectrum_t *spec, uint8_t *framebuffer) {
    memset(spec, 0, sizeof(*spec));
    spec->framebuffer = framebuffer;

    // Load Sinclair 48K ROM to 0x0000-0x3FFF
    memcpy(spec->memory, sinclair_48k_rom, sizeof(sinclair_48k_rom));

    spectrum_reset(spec);
}

void spectrum_reset(spectrum_t *spec) {
    Z80Reset(&spec->state);
    spec->border_color = 7; // White border by default
    spec->beeper_out = 0;
    spec->ear_in = 0;
    spec->frame_count = 0;
    spec->flash_state = false;
    spec->kempston_joy = 0;

    memset(spec->kbd_rows, 0xFF, sizeof(spec->kbd_rows));
    memset(spec->tvc_rows, 0, sizeof(spec->tvc_rows));
}

void spectrum_step_frame(spectrum_t *spec) {
    // Emulate 1 full frame (69,888 T-states @ 3.5 MHz)
    Z80Emulate(&spec->state, CYCLES_PER_FRAME, spec);

    // 50 Hz Vertical Retrace Maskable Interrupt (IM1 vector 0xFF)
    Z80Interrupt(&spec->state, 0xFF, spec);

    spec->frame_count++;
    if ((spec->frame_count & 15) == 0) {
        spec->flash_state = !spec->flash_state;
    }

    // Render ULA frame to TVC overlay buffer
    if (spec->framebuffer) {
        spectrum_ula_render_frame(&spec->memory[0x4000],
                                  spec->border_color,
                                  spec->flash_state,
                                  spec->framebuffer);
    }
}

static inline void spec_press_key(spectrum_t *spec, int row, int bit) {
    spec->kbd_rows[row] &= ~(1 << bit);
}

void spectrum_update_tvc_keyboard(spectrum_t *spec, uint8_t row_idx, uint8_t row_data) {
    if (row_idx >= 10) return;
    spec->tvc_rows[row_idx] = row_data;

    // Reset Spectrum keyboard matrix to all released (0xFF)
    memset(spec->kbd_rows, 0xFF, sizeof(spec->kbd_rows));
    spec->kempston_joy = 0;

    uint8_t r0 = spec->tvc_rows[0];
    uint8_t r1 = spec->tvc_rows[1];
    uint8_t r2 = spec->tvc_rows[2];
    uint8_t r3 = spec->tvc_rows[3];
    uint8_t r4 = spec->tvc_rows[4];
    uint8_t r5 = spec->tvc_rows[5];
    uint8_t r6 = spec->tvc_rows[6];
    uint8_t r7 = spec->tvc_rows[7];
    uint8_t r8 = spec->tvc_rows[8];

    // INS (Row 8, Bit 0): Quick load embedded snapshot (edge triggered)
    if (r8 & 0x01) {
        if (!spec->ins_key_latched) {
            spec->ins_key_latched = true;
            spectrum_load_sna(spec, test_game_sna, sizeof(test_game_sna));
            memset(spec->kbd_rows, 0xFF, sizeof(spec->kbd_rows));
            memset(spec->tvc_rows, 0, sizeof(spec->tvc_rows));
            return;
        }
    } else {
        spec->ins_key_latched = false;
    }

    // Modifiers
    // TVC SHIFT: Row 6, Bit 3 -> Spectrum CAPS SHIFT
    if (r6 & 0x08) spec_press_key(spec, 0, 0); // Caps Shift

    // TVC CTRL: Row 7, Bit 4 | ALT: Row 7, Bit 0 -> Spectrum SYMBOL SHIFT
    if ((r7 & 0x10) || (r7 & 0x01)) spec_press_key(spec, 7, 1); // Symbol Shift

    // TVC DEL (Row 5, Bit 0) -> DELETE (Caps Shift + 0)
    if (r5 & 0x01) {
        spec_press_key(spec, 0, 0); // Caps Shift
        spec_press_key(spec, 4, 0); // 0
    }

    // TVC RETURN / ENTER (Row 5, Bit 4) -> ENTER
    if (r5 & 0x10) spec_press_key(spec, 6, 0); // Enter

    // TVC SPACE (Row 7, Bit 5) -> SPACE
    // (Note: BREAK on Spectrum is SHIFT + SPACE, which works naturally when pressing TVC SHIFT + SPACE!)
    if (r7 & 0x20) spec_press_key(spec, 7, 0); // Space

    // TVC Built-in Joystick (Row 8) -> Kempston Joystick + Sinclair 5,6,7,8,0
    if (r8 & 0x02) { // UP (Bit 1) -> Kempston UP / Sinclair 7
        spec->kempston_joy |= 0x08;
        spec_press_key(spec, 4, 3); // 7
    }
    if (r8 & 0x04) { // DOWN (Bit 2) -> Kempston DOWN / Sinclair 6
        spec->kempston_joy |= 0x04;
        spec_press_key(spec, 4, 4); // 6
    }
    if (r8 & 0x40) { // LEFT (Bit 6) -> Kempston LEFT / Sinclair 5
        spec->kempston_joy |= 0x02;
        spec_press_key(spec, 3, 4); // 5
    }
    if (r8 & 0x20) { // RIGHT (Bit 5) -> Kempston RIGHT / Sinclair 8
        spec->kempston_joy |= 0x01;
        spec_press_key(spec, 4, 2); // 8
    }
    if (r8 & 0x08) { // FIRE (Bit 3) -> Kempston FIRE / Space / Sinclair 0
        spec->kempston_joy |= 0x10;
        spec_press_key(spec, 7, 0); // Space
        spec_press_key(spec, 4, 0); // 0
    }

    // Numbers (0..9)
    if (r0 & 0x40) spec_press_key(spec, 3, 0); // 1 (Row 0, Bit 6)
    if (r0 & 0x04) spec_press_key(spec, 3, 1); // 2 (Row 0, Bit 2)
    if (r0 & 0x02) spec_press_key(spec, 3, 2); // 3 (Row 0, Bit 1)
    if (r0 & 0x80) spec_press_key(spec, 3, 3); // 4 (Row 0, Bit 7)
    if (r0 & 0x01) spec_press_key(spec, 3, 4); // 5 (Row 0, Bit 0)
    if (r0 & 0x10) spec_press_key(spec, 4, 4); // 6 (Row 0, Bit 4)
    if (r1 & 0x80) spec_press_key(spec, 4, 3); // 7 (Row 1, Bit 7)
    if (r1 & 0x02) spec_press_key(spec, 4, 2); // 8 (Row 1, Bit 1)
    if (r1 & 0x04) spec_press_key(spec, 4, 1); // 9 (Row 1, Bit 2)
    if (r0 & 0x08) spec_press_key(spec, 4, 0); // 0 (Row 0, Bit 3)

    // Letters (Hungarian TVC matrix mapping)
    // Top row
    if (r2 & 0x40) spec_press_key(spec, 2, 0); // Q (Row 2, Bit 6)
    if (r2 & 0x04) spec_press_key(spec, 2, 1); // W (Row 2, Bit 2)
    if (r2 & 0x02) spec_press_key(spec, 2, 2); // E (Row 2, Bit 1)
    if (r2 & 0x80) spec_press_key(spec, 2, 3); // R (Row 2, Bit 7)
    if (r2 & 0x01) spec_press_key(spec, 2, 4); // T (Row 2, Bit 0)
    if (r6 & 0x40) spec_press_key(spec, 5, 4); // Y (Row 6, Bit 6)
    if (r3 & 0x80) spec_press_key(spec, 5, 3); // U (Row 3, Bit 7)
    if (r3 & 0x02) spec_press_key(spec, 5, 2); // I (Row 3, Bit 1)
    if (r3 & 0x04) spec_press_key(spec, 5, 1); // O (Row 3, Bit 2)
    if (r3 & 0x40) spec_press_key(spec, 5, 0); // P (Row 3, Bit 6)

    // Middle row
    if (r4 & 0x40) spec_press_key(spec, 1, 0); // A (Row 4, Bit 6)
    if (r4 & 0x04) spec_press_key(spec, 1, 1); // S (Row 4, Bit 2)
    if (r4 & 0x02) spec_press_key(spec, 1, 2); // D (Row 4, Bit 1)
    if (r4 & 0x80) spec_press_key(spec, 1, 3); // F (Row 4, Bit 7)
    if (r4 & 0x01) spec_press_key(spec, 1, 4); // G (Row 4, Bit 0)
    if (r4 & 0x10) spec_press_key(spec, 6, 4); // H (Row 4, Bit 4)
    if (r5 & 0x80) spec_press_key(spec, 6, 3); // J (Row 5, Bit 7)
    if (r5 & 0x02) spec_press_key(spec, 6, 2); // K (Row 5, Bit 1)
    if (r5 & 0x04) spec_press_key(spec, 6, 1); // L (Row 5, Bit 2)

    // Bottom row
    if (r2 & 0x10) spec_press_key(spec, 0, 1); // Z (Row 2, Bit 4)
    if (r6 & 0x04) spec_press_key(spec, 0, 2); // X (Row 6, Bit 2)
    if (r6 & 0x02) spec_press_key(spec, 0, 3); // C (Row 6, Bit 1)
    if (r6 & 0x80) spec_press_key(spec, 0, 4); // V (Row 6, Bit 7)
    if (r6 & 0x01) spec_press_key(spec, 7, 4); // B (Row 6, Bit 0)
    if (r6 & 0x10) spec_press_key(spec, 7, 3); // N (Row 6, Bit 4)
    if (r7 & 0x80) spec_press_key(spec, 7, 2); // M (Row 7, Bit 7)
}

bool spectrum_load_sna(spectrum_t *spec, const uint8_t *sna_data, size_t size) {
    if (size < 49179) return false;

    spec->state.i = sna_data[0];
    spec->state.alternates[Z80_HL] = (uint16_t)(sna_data[1] | (sna_data[2] << 8));
    spec->state.alternates[Z80_DE] = (uint16_t)(sna_data[3] | (sna_data[4] << 8));
    spec->state.alternates[Z80_BC] = (uint16_t)(sna_data[5] | (sna_data[6] << 8));
    spec->state.alternates[Z80_AF] = (uint16_t)(sna_data[7] | (sna_data[8] << 8));

    spec->state.registers.word[Z80_HL] = (uint16_t)(sna_data[9] | (sna_data[10] << 8));
    spec->state.registers.word[Z80_DE] = (uint16_t)(sna_data[11] | (sna_data[12] << 8));
    spec->state.registers.word[Z80_BC] = (uint16_t)(sna_data[13] | (sna_data[14] << 8));
    spec->state.registers.word[Z80_IY] = (uint16_t)(sna_data[15] | (sna_data[16] << 8));
    spec->state.registers.word[Z80_IX] = (uint16_t)(sna_data[17] | (sna_data[18] << 8));

    spec->state.iff1 = spec->state.iff2 = (sna_data[19] & 0x04) ? 1 : 0;
    spec->state.r = sna_data[20];
    spec->state.registers.word[Z80_AF] = (uint16_t)(sna_data[21] | (sna_data[22] << 8));
    spec->state.registers.word[Z80_SP] = (uint16_t)(sna_data[23] | (sna_data[24] << 8));
    spec->state.im = sna_data[25] & 0x03;
    spec->border_color = sna_data[26] & 0x07;

    // Load 48KB RAM (0x4000..0xFFFF)
    memcpy(&spec->memory[0x4000], &sna_data[27], 49152);

    // Pop PC from stack
    uint16_t sp = spec->state.registers.word[Z80_SP];
    spec->state.pc = (uint16_t)(spec->memory[sp] | (spec->memory[(uint16_t)(sp + 1)] << 8));
    spec->state.registers.word[Z80_SP] = (uint16_t)(sp + 2);

    return true;
}
