#include "spectrum.h"
#include "spectrum_ula.h"
#include "spectrum_rom.h"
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

    // All keyboard rows released (1 = open, 0 = closed)
    memset(spec->kbd_rows, 0xFF, sizeof(spec->kbd_rows));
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

void spectrum_update_tvc_keyboard(spectrum_t *spec, uint8_t row_idx, uint8_t row_data) {
    // Basic mapping: translates TVC matrix rows directly into Spectrum matrix
    // Row 0..7 map directly to Spectrum half-rows
    if (row_idx < 8) {
        spec->kbd_rows[row_idx] = ~row_data; // Spectrum: 0 = pressed, 1 = released
    }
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
