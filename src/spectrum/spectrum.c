#include "spectrum.h"
#include "spectrum_ula.h"
#include "spectrum_rom.h"
#include "dizzy_sna.h"
#include "diag_sna.h"
#include "commander.h"
#include <string.h>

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

    // Kempston Joystick: Port 0x1F
    if ((port & 0xFF) == 0x1F) {
        return spec->kempston_joy;
    }

    return 0xFF;
}

void spec_out_byte(spectrum_t *spec, uint16_t port, uint8_t val, int cycles) {
    // Port 0xFE: Border & Beeper
    if ((port & 0x01) == 0) {
        spec->border_color = val & 0x07;
        uint8_t new_beep = (val & 0x10) ? 1 : 0;
        if (new_beep != spec->beeper_out) {
            if (spec->audio_render_buf) {
                int start_samp = (spec->last_beeper_cycle * AUDIO_SAMPLES_PER_FRAME) / CYCLES_PER_FRAME;
                int end_samp = (cycles * AUDIO_SAMPLES_PER_FRAME) / CYCLES_PER_FRAME;
                if (start_samp < 0) start_samp = 0;
                if (end_samp > AUDIO_SAMPLES_PER_FRAME) end_samp = AUDIO_SAMPLES_PER_FRAME;
                uint32_t sample = spec->beeper_out ? ((210 << 16) | 210) : ((40 << 16) | 40);
                for (int i = start_samp; i < end_samp; i++) {
                    spec->audio_render_buf[i] = sample;
                }
            }
            spec->last_beeper_cycle = cycles;
            spec->beeper_out = new_beep;
        }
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
    spec->last_beeper_cycle = 0;
    spec->ear_in = 0;
    spec->frame_count = 0;
    spec->flash_state = false;
    spec->kempston_joy = 0;
    spec->ins_key_latched = false;
    spec->lock_key_latched = false;

    memset(spec->kbd_rows, 0xFF, sizeof(spec->kbd_rows));
    memset(spec->tvc_rows, 0, sizeof(spec->tvc_rows));
}

void spectrum_step_frame(spectrum_t *spec) {
    // Emulate 1 full frame (69,888 T-states @ 3.5 MHz)
    Z80Emulate(&spec->state, CYCLES_PER_FRAME, spec);

    // 50 Hz Vertical Retrace Maskable Interrupt (IM1 vector 0xFF)
    Z80Interrupt(&spec->state, 0xFF, spec);

    // Complete audio buffer for current frame
    if (spec->audio_render_buf) {
        int start_samp = (spec->last_beeper_cycle * AUDIO_SAMPLES_PER_FRAME) / CYCLES_PER_FRAME;
        if (start_samp < 0) start_samp = 0;
        if (start_samp > AUDIO_SAMPLES_PER_FRAME) start_samp = AUDIO_SAMPLES_PER_FRAME;
        uint32_t sample = spec->beeper_out ? ((210 << 16) | 210) : ((40 << 16) | 40);
        for (int i = start_samp; i < AUDIO_SAMPLES_PER_FRAME; i++) {
            spec->audio_render_buf[i] = sample;
        }
    }
    spec->last_beeper_cycle = 0;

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

void spectrum_update_tvc_keyboard(spectrum_t *spec, const uint8_t *matrix) {
    memcpy(spec->tvc_rows, matrix, 10);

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

    // INS (Row 8, Bit 0): Quick load snapshot (edge triggered)
    // INS alone -> Dizzy: Prince of the Yolkfolk
    // SHIFT + INS or CTRL + INS -> Audio & Video Test Program
    if (r8 & 0x01) {
        if (!spec->ins_key_latched) {
            spec->ins_key_latched = true;
            if ((r6 & 0x08) || (r7 & 0x10)) {
                spectrum_load_diag(spec);
            } else {
                spectrum_load_dizzy(spec);
            }
            return;
        }
    } else {
        spec->ins_key_latched = false;
    }

    // LOCK (Row 7, Bit 4): Open / Close USB Commander (edge triggered)
    if (r7 & 0x10) {
        if (!spec->lock_key_latched) {
            spec->lock_key_latched = true;
            commander_toggle();
            return;
        }
    } else {
        spec->lock_key_latched = false;
    }

    // Modifiers
    // TVC SHIFT: Row 6, Bit 3 -> Spectrum CAPS SHIFT
    if (r6 & 0x08) spec_press_key(spec, 0, 0); // Caps Shift

    // TVC ALT: Row 7, Bit 0 -> Spectrum SYMBOL SHIFT
    if (r7 & 0x01) spec_press_key(spec, 7, 1); // Symbol Shift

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
    if (r1 & 0x01) spec_press_key(spec, 4, 2); // 8 (Row 1, Bit 0)
    if (r0 & 0x20) spec_press_key(spec, 4, 1); // 9 (Row 0, Bit 5)
    if (r0 & 0x08) spec_press_key(spec, 4, 0); // 0 (Row 0, Bit 3)

    // Letters (A-Z)
    if (r2 & 0x40) spec_press_key(spec, 1, 0); // A (Row 2, Bit 6)
    if (r2 & 0x04) spec_press_key(spec, 1, 1); // S (Row 2, Bit 2)
    if (r2 & 0x02) spec_press_key(spec, 1, 2); // D (Row 2, Bit 1)
    if (r2 & 0x80) spec_press_key(spec, 1, 3); // F (Row 2, Bit 7)
    if (r2 & 0x01) spec_press_key(spec, 1, 4); // G (Row 2, Bit 0)

    if (r1 & 0x40) spec_press_key(spec, 2, 0); // Q (Row 1, Bit 6)
    if (r1 & 0x04) spec_press_key(spec, 2, 1); // W (Row 1, Bit 2)
    if (r1 & 0x02) spec_press_key(spec, 2, 2); // E (Row 1, Bit 1)
    if (r1 & 0x08) spec_press_key(spec, 2, 3); // R (Row 1, Bit 3)
    if (r1 & 0x10) spec_press_key(spec, 2, 4); // T (Row 1, Bit 4)

    if (r3 & 0x40) spec_press_key(spec, 0, 1); // Z (Row 3, Bit 6)
    if (r3 & 0x04) spec_press_key(spec, 0, 2); // X (Row 3, Bit 2)
    if (r3 & 0x02) spec_press_key(spec, 0, 3); // C (Row 3, Bit 1)
    if (r3 & 0x80) spec_press_key(spec, 0, 4); // V (Row 3, Bit 7)

    if (r3 & 0x01) spec_press_key(spec, 7, 4); // B (Row 3, Bit 0)
    if (r3 & 0x10) spec_press_key(spec, 7, 3); // N (Row 3, Bit 4)
    if (r7 & 0x80) spec_press_key(spec, 7, 2); // M (Row 7, Bit 7)

    if (r2 & 0x10) spec_press_key(spec, 5, 4); // H (Row 2, Bit 4)
    if (r2 & 0x20) spec_press_key(spec, 5, 3); // J (Row 2, Bit 5)
    if (r2 & 0x08) spec_press_key(spec, 5, 2); // K (Row 2, Bit 3)
    if (r3 & 0x20) spec_press_key(spec, 5, 1); // L (Row 3, Bit 5)

    if (r1 & 0x20) spec_press_key(spec, 5, 0); // Y (Row 1, Bit 5)
    if (r4 & 0x01) spec_press_key(spec, 6, 4); // U (Row 4, Bit 0)
    if (r4 & 0x80) spec_press_key(spec, 6, 3); // I (Row 4, Bit 7)
    if (r4 & 0x02) spec_press_key(spec, 6, 2); // O (Row 4, Bit 1)
    if (r4 & 0x04) spec_press_key(spec, 6, 1); // P (Row 4, Bit 2)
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

// .Z80 RLE: "ED ED nn bb" = nn times byte bb, everything else is literal.
// Decodes exactly dst_len bytes; returns false if the input runs out first.
static bool z80_decompress(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len) {
    size_t si = 0, di = 0;
    while (di < dst_len) {
        if (si >= src_len) return false;
        if (si + 3 < src_len && src[si] == 0xED && src[si + 1] == 0xED) {
            uint8_t count = src[si + 2];
            uint8_t val = src[si + 3];
            si += 4;
            for (uint8_t n = 0; n < count && di < dst_len; n++) dst[di++] = val;
        } else {
            dst[di++] = src[si++];
        }
    }
    return true;
}

static inline uint16_t z80_word(const uint8_t *d, size_t off) {
    return (uint16_t)(d[off] | (d[off + 1] << 8));
}

const char *spectrum_load_z80(spectrum_t *spec, const uint8_t *d, size_t size) {
    if (size < 30) return "Hibas .Z80 (tul rovid)";

    uint16_t pc = z80_word(d, 6);
    uint8_t flags1 = (d[12] == 0xFF) ? 1 : d[12];
    size_t data_off;
    bool v1 = (pc != 0);

    if (!v1) {
        // Version 2 / 3: extended header
        if (size < 32) return "Hibas .Z80 fejlec";
        uint16_t ext_len = z80_word(d, 30);
        if (ext_len != 23 && ext_len != 54 && ext_len != 55) return "Ismeretlen .Z80 verzio";
        if (size < 32u + ext_len) return "Hibas .Z80 fejlec";
        uint8_t hw = d[34];
        bool is48k = (ext_len == 23) ? (hw == 0 || hw == 1) : (hw == 0 || hw == 1 || hw == 3);
        if (!is48k) return "128K .Z80 nem tamogatott";
        pc = z80_word(d, 32);
        data_off = 32u + ext_len;
    } else {
        data_off = 30;
    }

    // RAM contents (0x4000..0xFFFF)
    if (v1) {
        const uint8_t *src = d + data_off;
        size_t src_len = size - data_off;
        if (flags1 & 0x20) {
            if (!z80_decompress(src, src_len, &spec->memory[0x4000], 49152)) {
                spectrum_reset(spec);
                return "Hibas .Z80 adat";
            }
        } else {
            if (src_len < 49152) return "Hibas .Z80 (rovid adat)";
            memcpy(&spec->memory[0x4000], src, 49152);
        }
    } else {
        int pages_loaded = 0;
        size_t off = data_off;
        while (off + 3 <= size) {
            uint16_t blen = z80_word(d, off);
            uint8_t page = d[off + 2];
            off += 3;
            size_t src_len = (blen == 0xFFFF) ? 16384 : blen;
            if (off + src_len > size) break;

            uint16_t addr = 0;
            if (page == 8) addr = 0x4000;
            else if (page == 4) addr = 0x8000;
            else if (page == 5) addr = 0xC000;

            if (addr) {
                bool ok = true;
                if (blen == 0xFFFF) memcpy(&spec->memory[addr], d + off, 16384);
                else ok = z80_decompress(d + off, src_len, &spec->memory[addr], 16384);
                if (!ok) {
                    spectrum_reset(spec);
                    return "Hibas .Z80 lap";
                }
                pages_loaded++;
            }
            off += src_len;
        }
        if (pages_loaded < 3) {
            spectrum_reset(spec);
            return "Hianyos .Z80 (lapok)";
        }
    }

    // Registers
    spec->state.registers.word[Z80_AF] = (uint16_t)((d[0] << 8) | d[1]);
    spec->state.registers.word[Z80_BC] = z80_word(d, 2);
    spec->state.registers.word[Z80_HL] = z80_word(d, 4);
    spec->state.registers.word[Z80_SP] = z80_word(d, 8);
    spec->state.i = d[10];
    spec->state.r = (d[11] & 0x7F) | ((flags1 & 0x01) << 7);
    spec->border_color = (flags1 >> 1) & 0x07;
    spec->state.registers.word[Z80_DE] = z80_word(d, 13);
    spec->state.alternates[Z80_BC] = z80_word(d, 15);
    spec->state.alternates[Z80_DE] = z80_word(d, 17);
    spec->state.alternates[Z80_HL] = z80_word(d, 19);
    spec->state.alternates[Z80_AF] = (uint16_t)((d[21] << 8) | d[22]);
    spec->state.registers.word[Z80_IY] = z80_word(d, 23);
    spec->state.registers.word[Z80_IX] = z80_word(d, 25);
    spec->state.iff1 = d[27] ? 1 : 0;
    spec->state.iff2 = d[28] ? 1 : 0;
    spec->state.im = d[29] & 0x03;
    spec->state.pc = pc;

    memset(spec->kbd_rows, 0xFF, sizeof(spec->kbd_rows));
    return NULL;
}

void spectrum_load_dizzy(spectrum_t *spec) {
    spectrum_load_sna(spec, dizzy_sna, sizeof(dizzy_sna));
    memset(spec->kbd_rows, 0xFF, sizeof(spec->kbd_rows));
    memset(spec->tvc_rows, 0, sizeof(spec->tvc_rows));
}

void spectrum_load_diag(spectrum_t *spec) {
    spectrum_load_sna(spec, diag_sna, sizeof(diag_sna));
    memset(spec->kbd_rows, 0xFF, sizeof(spec->kbd_rows));
    memset(spec->tvc_rows, 0, sizeof(spec->tvc_rows));
}
