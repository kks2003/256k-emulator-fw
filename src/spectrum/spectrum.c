#include "spectrum.h"
#include "spectrum_ula.h"
#include "spectrum_rom.h"
#include "test_game.h"
#include <string.h>

#define CYCLES_PER_FRAME 69888 // 3.5 MHz / 50 Hz

static uint8_t spec_mem_read(z80_t *cpu, uint16_t addr) {
    spectrum_t *spec = (spectrum_t *)cpu->userdata;
    return spec->memory[addr];
}

static void spec_mem_write(z80_t *cpu, uint16_t addr, uint8_t val) {
    spectrum_t *spec = (spectrum_t *)cpu->userdata;
    // 0x0000 - 0x3FFF is ROM (write-protected in 48K)
    if (addr >= 0x4000) {
        spec->memory[addr] = val;
    }
}

static uint8_t spec_io_read(z80_t *cpu, uint16_t port) {
    spectrum_t *spec = (spectrum_t *)cpu->userdata;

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

    // Default floating bus value
    return 0xFF;
}

static void spec_io_write(z80_t *cpu, uint16_t port, uint8_t val) {
    spectrum_t *spec = (spectrum_t *)cpu->userdata;

    // Port 0xFE: Border & Beeper
    if ((port & 0x01) == 0) {
        spec->border_color = val & 0x07;
        spec->beeper_out = (val & 0x10) ? 1 : 0;
    }
}

void spectrum_init(spectrum_t *spec, uint8_t *framebuffer) {
    memset(spec, 0, sizeof(*spec));
    spec->framebuffer = framebuffer;

    // Copy Sinclair 48K ROM to 0x0000-0x3FFF
    memcpy(spec->memory, sinclair_48k_rom, sizeof(sinclair_48k_rom));

    spec->cpu.mem_read = spec_mem_read;
    spec->cpu.mem_write = spec_mem_write;
    spec->cpu.io_read = spec_io_read;
    spec->cpu.io_write = spec_io_write;
    spec->cpu.userdata = spec;

    spectrum_reset(spec);
}

void spectrum_reset(spectrum_t *spec) {
    z80_reset(&spec->cpu);
    spec->border_color = 7; // White border by default
    spec->beeper_out = 0;
    spec->ear_in = 0;
    spec->frame_count = 0;
    spec->flash_state = false;

    spec->kempston_joy = 0;

    // All keyboard rows released (1 = open, 0 = closed)
    memset(spec->kbd_rows, 0xFF, sizeof(spec->kbd_rows));
    memset(spec->tvc_rows, 0, sizeof(spec->tvc_rows));
}

void spectrum_step_frame(spectrum_t *spec) {
    uint32_t start_cycles = spec->cpu.cycles;
    uint32_t target_cycles = start_cycles + CYCLES_PER_FRAME;

    while (spec->cpu.cycles < target_cycles) {
        int c = z80_step(&spec->cpu);
        spec->cpu.cycles += c;
    }

    // Frame interrupt (50 Hz, vector 0xFF / IM1)
    z80_request_irq(&spec->cpu, 0xFF);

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

    // Row 0
    uint8_t r0 = spec->tvc_rows[0];
    if (r0 & (1 << 0)) spec_press_key(spec, 3, 4); // 5
    if (r0 & (1 << 1)) spec_press_key(spec, 3, 2); // 3
    if (r0 & (1 << 2)) spec_press_key(spec, 3, 1); // 2
    if (r0 & (1 << 4)) spec_press_key(spec, 4, 4); // 6
    if (r0 & (1 << 6)) spec_press_key(spec, 3, 0); // 1
    if (r0 & (1 << 7)) spec_press_key(spec, 3, 3); // 4

    // ESC: ALT+ESC = Reset Spectrum, sima ESC = BREAK (Caps Shift + Space)
    if (r0 & (1 << 5)) {
        if (spec->tvc_rows[7] & (1 << 0)) { // ALT is lenyomva
            spectrum_reset(spec);
        } else {
            spec_press_key(spec, 0, 0); // Caps Shift
            spec_press_key(spec, 7, 0); // Space -> BREAK
        }
    }

    // Row 1
    uint8_t r1 = spec->tvc_rows[1];
    if (r1 & (1 << 1)) spec_press_key(spec, 4, 2); // 8
    if (r1 & (1 << 2)) spec_press_key(spec, 4, 1); // 9
    if (r1 & (1 << 3)) { spec_press_key(spec, 7, 1); spec_press_key(spec, 6, 3); } // - -> Sym+J
    if (r1 & (1 << 6)) spec_press_key(spec, 4, 0); // 0
    if (r1 & (1 << 7)) spec_press_key(spec, 4, 3); // 7

    // Row 2 (QWERTZ: TVC-n T utan a Z jon!)
    uint8_t r2 = spec->tvc_rows[2];
    if (r2 & (1 << 0)) spec_press_key(spec, 2, 4); // T
    if (r2 & (1 << 1)) spec_press_key(spec, 2, 2); // E
    if (r2 & (1 << 2)) spec_press_key(spec, 2, 1); // W
    if (r2 & (1 << 4)) spec_press_key(spec, 0, 1); // Z gomb (Spectrum 'Z')
    if (r2 & (1 << 6)) spec_press_key(spec, 2, 0); // Q
    if (r2 & (1 << 7)) spec_press_key(spec, 2, 3); // R

    // Row 3
    uint8_t r3 = spec->tvc_rows[3];
    if (r3 & (1 << 1)) spec_press_key(spec, 5, 2); // I
    if (r3 & (1 << 2)) spec_press_key(spec, 5, 1); // O
    if (r3 & (1 << 6)) spec_press_key(spec, 5, 0); // P
    if (r3 & (1 << 7)) spec_press_key(spec, 5, 3); // U

    // Row 4
    uint8_t r4 = spec->tvc_rows[4];
    if (r4 & (1 << 0)) spec_press_key(spec, 1, 4); // G
    if (r4 & (1 << 1)) spec_press_key(spec, 1, 2); // D
    if (r4 & (1 << 2)) spec_press_key(spec, 1, 1); // S
    if (r4 & (1 << 4)) spec_press_key(spec, 6, 4); // H
    if (r4 & (1 << 6)) spec_press_key(spec, 1, 0); // A
    if (r4 & (1 << 7)) spec_press_key(spec, 1, 3); // F

    // Row 5
    uint8_t r5 = spec->tvc_rows[5];
    if (r5 & (1 << 0)) { spec_press_key(spec, 0, 0); spec_press_key(spec, 4, 0); } // DEL -> DELETE (Caps+0)
    if (r5 & (1 << 1)) spec_press_key(spec, 6, 2); // K
    if (r5 & (1 << 2)) spec_press_key(spec, 6, 1); // L
    if (r5 & (1 << 3)) { spec_press_key(spec, 7, 1); spec_press_key(spec, 5, 1); } // : -> Sym+O
    if (r5 & (1 << 4)) spec_press_key(spec, 6, 0); // RETURN -> Spectrum ENTER
    if (r5 & (1 << 6)) { spec_press_key(spec, 7, 1); spec_press_key(spec, 5, 2); } // ; -> Sym+I
    if (r5 & (1 << 7)) spec_press_key(spec, 6, 3); // J

    // Row 6 (QWERTZ: TVC-n a lent a Shift es X kozott Y van!)
    uint8_t r6 = spec->tvc_rows[6];
    if (r6 & (1 << 0)) spec_press_key(spec, 7, 4); // B
    if (r6 & (1 << 1)) spec_press_key(spec, 0, 3); // C
    if (r6 & (1 << 2)) spec_press_key(spec, 0, 2); // X
    if (r6 & (1 << 3)) spec_press_key(spec, 0, 0); // SHIFT -> CAPS SHIFT
    if (r6 & (1 << 4)) spec_press_key(spec, 7, 3); // N
    if (r6 & (1 << 6)) spec_press_key(spec, 5, 4); // Y gomb (Spectrum 'Y')
    if (r6 & (1 << 7)) spec_press_key(spec, 0, 4); // V

    // Row 7
    uint8_t r7 = spec->tvc_rows[7];
    if (r7 & (1 << 0)) spec_press_key(spec, 7, 1); // ALT -> SYMBOL SHIFT
    if (r7 & (1 << 1)) { spec_press_key(spec, 7, 1); spec_press_key(spec, 7, 3); } // , -> Sym+N
    if (r7 & (1 << 2)) { spec_press_key(spec, 7, 1); spec_press_key(spec, 7, 2); } // . -> Sym+M
    if (r7 & (1 << 4)) spec_press_key(spec, 7, 1); // CTRL -> SYMBOL SHIFT
    if (r7 & (1 << 5)) spec_press_key(spec, 7, 0); // SPACE
    if (r7 & (1 << 6)) { spec_press_key(spec, 7, 1); spec_press_key(spec, 0, 4); } // / -> Sym+V
    if (r7 & (1 << 7)) spec_press_key(spec, 7, 2); // M

    // Row 8: TVC Beépített Botkormány (Joystick 1) & INS gomb
    uint8_t r8 = spec->tvc_rows[8];
    if (r8 & (1 << 0)) { // INS gomb: Gyors játékbetöltés (Pooyan)
        spectrum_load_sna(spec, test_game_sna, sizeof(test_game_sna));
    }
    if (r8 & (1 << 1)) { // Botkormány FEL
        spec_press_key(spec, 0, 0); spec_press_key(spec, 4, 3); // Caps+7 (Cursor UP)
        spec->kempston_joy |= 0x08; // Kempston UP
    }
    if (r8 & (1 << 2)) { // Botkormány LE
        spec_press_key(spec, 0, 0); spec_press_key(spec, 4, 4); // Caps+6 (Cursor DOWN)
        spec->kempston_joy |= 0x04; // Kempston DOWN
    }
    if (r8 & (1 << 3)) { // Botkormány TŰZ (benyomás)
        spec->kempston_joy |= 0x10; // Kempston FIRE
    }
    if (r8 & (1 << 4)) { // Botkormány TŰZ 2
        spec->kempston_joy |= 0x10;
    }
    if (r8 & (1 << 5)) { // Botkormány JOBBRA
        spec_press_key(spec, 0, 0); spec_press_key(spec, 4, 2); // Caps+8 (Cursor RIGHT)
        spec->kempston_joy |= 0x01; // Kempston RIGHT
    }
    if (r8 & (1 << 6)) { // Botkormány BALRA
        spec_press_key(spec, 0, 0); spec_press_key(spec, 3, 4); // Caps+5 (Cursor LEFT)
        spec->kempston_joy |= 0x02; // Kempston LEFT
    }

    // Row 9: JOY2
    uint8_t r9 = spec->tvc_rows[9];
    if (r9 & (1 << 1)) spec->kempston_joy |= 0x08; // UP
    if (r9 & (1 << 2)) spec->kempston_joy |= 0x04; // DOWN
    if (r9 & (1 << 3)) spec->kempston_joy |= 0x10; // FIRE
    if (r9 & (1 << 5)) spec->kempston_joy |= 0x01; // RIGHT
    if (r9 & (1 << 6)) spec->kempston_joy |= 0x02; // LEFT
}

bool spectrum_load_sna(spectrum_t *spec, const uint8_t *sna, size_t size) {
    if (size != 49179 && size != 131103) {
        return false;
    }

    // Parse SNA header
    spec->cpu.i = sna[0];
    spec->cpu.hl_prime = (uint16_t)(sna[1] | (sna[2] << 8));
    spec->cpu.de_prime = (uint16_t)(sna[3] | (sna[4] << 8));
    spec->cpu.bc_prime = (uint16_t)(sna[5] | (sna[6] << 8));
    spec->cpu.af_prime = (uint16_t)(sna[7] | (sna[8] << 8));

    spec->cpu.hl = (uint16_t)(sna[9] | (sna[10] << 8));
    spec->cpu.de = (uint16_t)(sna[11] | (sna[12] << 8));
    spec->cpu.bc = (uint16_t)(sna[13] | (sna[14] << 8));
    spec->cpu.iy = (uint16_t)(sna[15] | (sna[16] << 8));
    spec->cpu.ix = (uint16_t)(sna[17] | (sna[18] << 8));

    spec->cpu.iff1 = (sna[19] & 0x04) != 0;
    spec->cpu.iff2 = spec->cpu.iff1;
    spec->cpu.r = sna[20];
    spec->cpu.af = (uint16_t)(sna[21] | (sna[22] << 8));
    spec->cpu.sp = (uint16_t)(sna[23] | (sna[24] << 8));
    spec->cpu.im = sna[25];
    spec->border_color = sna[26] & 0x07;

    // Load 48KB RAM (0x4000 to 0xFFFF)
    memcpy(&spec->memory[0x4000], &sna[27], 49152);

    // Pop PC from stack
    uint8_t pcl = spec->memory[spec->cpu.sp++];
    uint8_t pch = spec->memory[spec->cpu.sp++];
    spec->cpu.pc = (uint16_t)(pcl | (pch << 8));

    spec->cpu.halted = false;
    return true;
}
