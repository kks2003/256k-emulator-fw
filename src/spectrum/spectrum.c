#include "spectrum.h"
#include "emu_mem.h"
#include "spectrum_ula.h"
#include "spectrum_rom.h"
#include "spectrum128_rom.h"
#include "commander.h"
#include "spectrum_tape.h"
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
                int start_samp = (spec->last_beeper_cycle * AUDIO_SAMPLES_PER_FRAME) / spec->cycles_per_frame;
                int end_samp = (cycles * AUDIO_SAMPLES_PER_FRAME) / spec->cycles_per_frame;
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

// -----------------------------------------------------------------------------
// ZX Spectrum 128K: port 0x7FFD paging and the AY-3-8912 (ports as decoded in
// MAME's sinclair/spec128.cpp: 7FFD = A15 and A1 low, FFFD = A15 A14 high and
// A1 low (select / read), BFFD = A15 high, A14 and A1 low (write)).
// -----------------------------------------------------------------------------
static int autotype_pos = -1;   // auto-typing after a tape is inserted (below)

static inline uint8_t *bank128(spectrum_t *spec, int bank) {
    return spec->memory + (bank & 7) * 0x4000;
}

static void spec128_map(spectrum_t *spec) {
    uint8_t p = spec->port_7ffd;
    z80bus_map(&spec->bus, 0x0000, 0x4000, (p & 0x10) ? spectrum128_rom1 : spectrum128_rom0, NULL);
    z80bus_map(&spec->bus, 0x4000, 0x4000, bank128(spec, 5), bank128(spec, 5));
    z80bus_map(&spec->bus, 0x8000, 0x4000, bank128(spec, 2), bank128(spec, 2));
    z80bus_map(&spec->bus, 0xC000, 0x4000, bank128(spec, p & 7), bank128(spec, p & 7));
    spec->screen = bank128(spec, (p & 0x08) ? 7 : 5);
}

static uint8_t spec_bus_in(z80_bus_t *bus, uint16_t port) {
    spectrum_t *spec = (spectrum_t *)bus;
    if (!(port & 1)) {                                  // EAR: tape signal
        spec->ear_reads++;
        spec->ear_in = spec->tape_playing
                     ? zxtape_level_at(spec->tape_time + (uint32_t)bus->in_cycles) : 0;
    }
    if (spec->model == SPECTRUM_128K && (port & 0xC002) == 0xC000) {
        return ay_read(&spec->ay);
    }
    return spec_in_byte(spec, port);
}

static void spec_bus_out(z80_bus_t *bus, uint16_t port, uint8_t val, int cycles) {
    spectrum_t *spec = (spectrum_t *)bus;
    if (spec->model == SPECTRUM_128K) {
        if ((port & 0x8002) == 0x0000 && !(spec->port_7ffd & 0x20)) {
            spec->port_7ffd = val;
            spec128_map(spec);
        }
        if ((port & 0xC002) == 0xC000) ay_select(&spec->ay, val);
        else if ((port & 0xC002) == 0x8000) ay_write(&spec->ay, val, cycles, spec->ay_buf);
    }
    spec_out_byte(spec, port, val, cycles);
}

void spectrum_init_model(spectrum_t *spec, uint8_t *framebuffer, spectrum_model_t model) {
    uint32_t *audio = spec->audio_render_buf;
    memset(spec, 0, sizeof(*spec));
    spec->framebuffer = framebuffer;
    spec->audio_render_buf = audio;
    spec->memory = emu_machine_ram();
    emu_machine_ram_claim(EMU_OWNER_SPECTRUM);
    // The tape time starts again: no half-played tape (or one of another
    // machine, whose image is no longer in PSRAM) may stay in the player
    zxtape_eject();
    autotype_pos = -1;
    spec->model = model;
    spec->bus.in = spec_bus_in;
    spec->bus.out = spec_bus_out;

    if (model == SPECTRUM_128K) {
        memset(spec->memory, 0, 8 * 0x4000);
        spec->cycles_per_frame = CYCLES_PER_FRAME_128;
        ay_init(&spec->ay, SPECTRUM128_AY_CLOCK, CYCLES_PER_FRAME_128);
    } else {
        memset(spec->memory, 0, 0x10000);
        spec->cycles_per_frame = CYCLES_PER_FRAME;
        // Load Sinclair 48K ROM to 0x0000-0x3FFF
        // (through a volatile pointer: otherwise the compiler puts a second copy
        // of the constant into .rodata, 16 kB of RAM)
        const uint8_t *volatile rom = sinclair_48k_rom;
        memcpy(spec->memory, rom, sizeof(sinclair_48k_rom));
        // 48K memory map: ROM (read only) + 48K RAM
        z80bus_map(&spec->bus, 0x0000, 0x4000, spec->memory, NULL);
        z80bus_map(&spec->bus, 0x4000, 0xC000, spec->memory + 0x4000, spec->memory + 0x4000);
        spec->screen = spec->memory + 0x4000;
    }
    spectrum_reset(spec);
}

void spectrum_init(spectrum_t *spec, uint8_t *framebuffer) {
    spectrum_init_model(spec, framebuffer, SPECTRUM_48K);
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
    spec->lock_key_latched = false;

    memset(spec->kbd_rows, 0xFF, sizeof(spec->kbd_rows));
    memset(spec->tvc_rows, 0, sizeof(spec->tvc_rows));

    if (spec->model == SPECTRUM_128K) {
        spec->port_7ffd = 0;
        spec128_map(spec);
        ay_reset(&spec->ay);
    }
}

// Tape speed-up: frames run per TVC frame while the tape plays
#define TAPE_TURBO_FRAMES 8

// A loader polls the EAR bit about a thousand times per frame (the keyboard
// scan only a few times): then the tape plays; it stops after a few frames
// without loading (e.g. while the program prints or between game levels).
#define TAPE_POLLS_PER_FRAME 200
#define TAPE_STOP_FRAMES     100   // 2 s: the ROM waits ~1 s after the first edge

static void tape_frame_done(spectrum_t *spec) {
    static int idle;
    if (spec->tape_playing) spec->tape_time += (uint32_t)spec->cycles_per_frame;
    if (spec->ear_reads > TAPE_POLLS_PER_FRAME) idle = 0;
    else if (idle < TAPE_STOP_FRAMES) idle++;
    spec->tape_playing = zxtape_loaded() && !zxtape_finished() && idle < TAPE_STOP_FRAMES;
    spec->ear_reads = 0;
}

void spectrum_step_frame(spectrum_t *spec) {
    if (spec->tape_playing) {
        // fast loading: extra frames without picture and sound
        uint32_t *audio = spec->audio_render_buf;
        spec->audio_render_buf = NULL;
        for (int i = 1; i < TAPE_TURBO_FRAMES && spec->tape_playing; i++) {
            Z80Emulate(&spec->state, spec->cycles_per_frame, spec);
            Z80Interrupt(&spec->state, 0xFF, spec);
            if (spec->model == SPECTRUM_128K) ay_end_frame(&spec->ay, NULL);
            spec->last_beeper_cycle = 0;
            tape_frame_done(spec);
        }
        spec->audio_render_buf = audio;
    }

    // Emulate 1 full frame (48K: 69,888 T-states @ 3.5 MHz, 128K: 70,908)
    Z80Emulate(&spec->state, spec->cycles_per_frame, spec);
    tape_frame_done(spec);

    // 50 Hz Vertical Retrace Maskable Interrupt (IM1 vector 0xFF)
    Z80Interrupt(&spec->state, 0xFF, spec);

    // Complete audio buffer for current frame
    if (spec->audio_render_buf) {
        int start_samp = (spec->last_beeper_cycle * AUDIO_SAMPLES_PER_FRAME) / spec->cycles_per_frame;
        if (start_samp < 0) start_samp = 0;
        if (start_samp > AUDIO_SAMPLES_PER_FRAME) start_samp = AUDIO_SAMPLES_PER_FRAME;
        uint32_t sample = spec->beeper_out ? ((210 << 16) | 210) : ((40 << 16) | 40);
        for (int i = start_samp; i < AUDIO_SAMPLES_PER_FRAME; i++) {
            spec->audio_render_buf[i] = sample;
        }
    }
    spec->last_beeper_cycle = 0;

    // 128K: mix the AY into the 16-bit DAC (GPIO46 low byte, GPIO47 high byte)
    if (spec->model == SPECTRUM_128K) {
        ay_end_frame(&spec->ay, spec->ay_buf);
        if (spec->audio_render_buf) {
            for (int i = 0; i < AUDIO_SAMPLES_PER_FRAME; i++) {
                uint32_t beep = spec->audio_render_buf[i] & 0xFF;   // 8-bit beeper level
                uint32_t v = beep * 257u * 3u / 4u + spec->ay_buf[i]; // <= 0xDE39
                spec->audio_render_buf[i] = ((v >> 8) << 16) | (v & 0xFF);
            }
        }
    }

    spec->frame_count++;
    if ((spec->frame_count & 15) == 0) {
        spec->flash_state = !spec->flash_state;
    }

    // Render ULA frame to TVC overlay buffer
    if (spec->framebuffer) {
        spectrum_ula_render_frame(spec->screen,
                                  spec->border_color,
                                  spec->flash_state,
                                  spec->framebuffer);
    }
}

static inline void spec_press_key(spectrum_t *spec, int row, int bit) {
    spec->kbd_rows[row] &= ~(1 << bit);
}

// Auto-typing after a tape is inserted: key steps (row << 4 | bit, up to
// two keys each, 0xFF = none), each held 4 frames and released 4 frames
static const uint8_t *autotype_steps;
static int autotype_len, autotype_wait;

static void autotype_keys(spectrum_t *spec) {
    if (autotype_pos < 0) return;
    if (autotype_wait > 0) { autotype_wait--; return; }
    int step = autotype_pos / 8;
    if (step >= autotype_len) { autotype_pos = -1; return; }
    if ((autotype_pos & 7) < 4) {
        for (int k = 0; k < 2; k++) {
            uint8_t c = autotype_steps[step * 2 + k];
            if (c != 0xFF) spec_press_key(spec, c >> 4, c & 7);
        }
    }
    autotype_pos++;
}

const char *spectrum_insert_tape(spectrum_t *spec, const uint8_t *data, size_t size, bool tzx) {
    spectrum_init_model(spec, spec->framebuffer, spec->model);
    const char *err = zxtape_insert(data, size, tzx);
    if (err) return err;
    // 48K: LOAD "" ENTER (J, SYMBOL SHIFT + P twice, ENTER); 128K: the menu's
    // first item, Tape Loader: ENTER
    static const uint8_t load48[] = { 0x63, 0xFF, 0x71, 0x50, 0x71, 0x50, 0x60, 0xFF };
    static const uint8_t load128[] = { 0x60, 0xFF };
    if (spec->model == SPECTRUM_128K) {
        autotype_steps = load128;
        autotype_len = 1;
        autotype_wait = 100;
    } else {
        autotype_steps = load48;
        autotype_len = 4;
        autotype_wait = 150;
    }
    autotype_pos = 0;
    return NULL;
}

void spectrum_update_tvc_keyboard(spectrum_t *spec, const uint8_t *matrix) {
    memcpy(spec->tvc_rows, matrix, 10);

    // Reset Spectrum keyboard matrix to all released (0xFF)
    memset(spec->kbd_rows, 0xFF, sizeof(spec->kbd_rows));
    spec->kempston_joy = 0;

    uint8_t r5 = spec->tvc_rows[5];
    uint8_t r6 = spec->tvc_rows[6];
    uint8_t r7 = spec->tvc_rows[7];
    uint8_t r8 = spec->tvc_rows[8];

    // LOCK (Row 6, Bit 5): Open / Close USB Commander (edge triggered)
    if (r6 & 0x20) {
        if (!spec->lock_key_latched) {
            spec->lock_key_latched = true;
            commander_toggle();
            return;
        }
    } else {
        spec->lock_key_latched = false;
    }

    autotype_keys(spec);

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
    // FIRE (Row 8, Bit 3) or the virtual fire keys É / Á / Ű (Row 5, Bits
    // 6 / 3 / 5: free keys right of L, comfortable for the right hand)
    // -> Kempston FIRE / Space / Sinclair 0
    if ((r8 & 0x08) || (r5 & (0x40 | 0x08 | 0x20))) {
        spec->kempston_joy |= 0x10;
        spec_press_key(spec, 7, 0); // Space
        spec_press_key(spec, 4, 0); // 0
    }

    // Character keys: TVC matrix position -> Spectrum half-row / bit.
    // TVC matrix (row selected by port $03, read on port $58), from the TVC
    // OS documentation and MAME's tvc.cpp (QWERTZ: Z is on the top row,
    // Y on the bottom row - keys are mapped by their label):
    //   0: 4 1 I 6 0 2 3 5     1: 7 O O * U 9 8 ^     2: R Q @ Z ; W E T
    //   3: U P U [ O O I ]     4: F A < H \ S D G     5: J E U RET A L K DEL
    //   6: V Y LOCK N SHIFT X C B                     7: M = SPC CTRL ESC . , ALT
    //   (b7 ... b0; accented letters shown without accents)
    // Spectrum half-rows (kbd_rows index = address line A8+n):
    //   0: CS Z X C V   1: A S D F G   2: Q W E R T   3: 1 2 3 4 5
    //   4: 0 9 8 7 6    5: P O I U Y   6: ENT L K J H 7: SPC SS M N B
    static const struct { uint8_t tvc_row, tvc_mask, spec_row, spec_bit; } keymap[] = {
        // Digits
        {0, 0x40, 3, 0}, {0, 0x04, 3, 1}, {0, 0x02, 3, 2}, {0, 0x80, 3, 3}, {0, 0x01, 3, 4}, // 1 2 3 4 5
        {0, 0x08, 4, 0}, {1, 0x04, 4, 1}, {1, 0x02, 4, 2}, {1, 0x80, 4, 3}, {0, 0x10, 4, 4}, // 0 9 8 7 6
        // Q W E R T
        {2, 0x40, 2, 0}, {2, 0x04, 2, 1}, {2, 0x02, 2, 2}, {2, 0x80, 2, 3}, {2, 0x01, 2, 4},
        // A S D F G
        {4, 0x40, 1, 0}, {4, 0x04, 1, 1}, {4, 0x02, 1, 2}, {4, 0x80, 1, 3}, {4, 0x01, 1, 4},
        // Z X C V
        {2, 0x10, 0, 1}, {6, 0x04, 0, 2}, {6, 0x02, 0, 3}, {6, 0x80, 0, 4},
        // P O I U Y
        {3, 0x40, 5, 0}, {3, 0x04, 5, 1}, {3, 0x02, 5, 2}, {3, 0x80, 5, 3}, {6, 0x40, 5, 4},
        // ENTER L K J H
        {5, 0x10, 6, 0}, {5, 0x04, 6, 1}, {5, 0x02, 6, 2}, {5, 0x80, 6, 3}, {4, 0x10, 6, 4},
        // SPACE M N B
        {7, 0x20, 7, 0}, {7, 0x80, 7, 2}, {6, 0x10, 7, 3}, {6, 0x01, 7, 4},
    };
    for (size_t k = 0; k < sizeof(keymap) / sizeof(keymap[0]); k++) {
        if (spec->tvc_rows[keymap[k].tvc_row] & keymap[k].tvc_mask) {
            spec_press_key(spec, keymap[k].spec_row, keymap[k].spec_bit);
        }
    }

    // TVC ',' and '.' -> Spectrum SYMBOL SHIFT + N / M
    if (r7 & 0x02) { spec_press_key(spec, 7, 1); spec_press_key(spec, 7, 3); }
    if (r7 & 0x04) { spec_press_key(spec, 7, 1); spec_press_key(spec, 7, 2); }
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

// Ensure the machine model; re-initializes the machine if it differs
static void spec_set_model(spectrum_t *spec, spectrum_model_t model) {
    if (spec->model != model || emu_machine_ram_owner() != EMU_OWNER_SPECTRUM) {
        spectrum_init_model(spec, spec->framebuffer, model);
    }
}

const char *spectrum_load_z80(spectrum_t *spec, const uint8_t *d, size_t size) {
    if (size < 30) return "Hibás .Z80 (túl rövid)";

    uint16_t pc = z80_word(d, 6);
    uint8_t flags1 = (d[12] == 0xFF) ? 1 : d[12];
    size_t data_off;
    bool v1 = (pc != 0);
    bool is128 = false;
    uint16_t ext_len = 0;

    if (!v1) {
        // Version 2 / 3: extended header
        if (size < 32) return "Hibás .Z80 fejléc";
        ext_len = z80_word(d, 30);
        if (ext_len != 23 && ext_len != 54 && ext_len != 55) return "Ismeretlen .Z80 verzió";
        if (size < 32u + ext_len) return "Hibás .Z80 fejléc";
        uint8_t hw = d[34];
        // v2: 3, 4 = 128K; v3: 4.. = 128K / +2 / +3 / Pentagon (run as 128K)
        is128 = (ext_len == 23) ? (hw == 3 || hw == 4) : (hw >= 4);
        pc = z80_word(d, 32);
        data_off = 32u + ext_len;
    } else {
        data_off = 30;
    }

    spec_set_model(spec, is128 ? SPECTRUM_128K : SPECTRUM_48K);
    if (is128) {
        spec->port_7ffd = d[35];
        spec128_map(spec);
    }

    // RAM contents
    if (v1) {
        const uint8_t *src = d + data_off;
        size_t src_len = size - data_off;
        if (flags1 & 0x20) {
            if (!z80_decompress(src, src_len, &spec->memory[0x4000], 49152)) {
                spectrum_reset(spec);
                return "Hibás .Z80 adat";
            }
        } else {
            if (src_len < 49152) return "Hibás .Z80 (rövid adat)";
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

            uint8_t *dst = NULL;
            if (is128) {
                if (page >= 3 && page <= 10) dst = bank128(spec, page - 3);   // RAM bank 0..7
            } else {
                if (page == 8) dst = &spec->memory[0x4000];
                else if (page == 4) dst = &spec->memory[0x8000];
                else if (page == 5) dst = &spec->memory[0xC000];
            }

            if (dst) {
                bool ok = true;
                if (blen == 0xFFFF) memcpy(dst, d + off, 16384);
                else ok = z80_decompress(d + off, src_len, dst, 16384);
                if (!ok) {
                    spectrum_reset(spec);
                    return "Hibás .Z80 lap";
                }
                pages_loaded++;
            }
            off += src_len;
        }
        if (pages_loaded < (is128 ? 8 : 3)) {
            spectrum_reset(spec);
            return "Hiányos .Z80 (lapok)";
        }
        if (is128) {                                   // AY registers
            for (int r = 0; r < 16; r++) ay_set_reg(&spec->ay, (uint8_t)r, d[39 + r]);
            ay_select(&spec->ay, d[38]);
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

// .SNA header registers (27 bytes), common to the 48K and 128K formats
static void sna_registers(spectrum_t *spec, const uint8_t *s) {
    spec->state.i = s[0];
    spec->state.alternates[Z80_HL] = (uint16_t)(s[1] | (s[2] << 8));
    spec->state.alternates[Z80_DE] = (uint16_t)(s[3] | (s[4] << 8));
    spec->state.alternates[Z80_BC] = (uint16_t)(s[5] | (s[6] << 8));
    spec->state.alternates[Z80_AF] = (uint16_t)(s[7] | (s[8] << 8));
    spec->state.registers.word[Z80_HL] = (uint16_t)(s[9] | (s[10] << 8));
    spec->state.registers.word[Z80_DE] = (uint16_t)(s[11] | (s[12] << 8));
    spec->state.registers.word[Z80_BC] = (uint16_t)(s[13] | (s[14] << 8));
    spec->state.registers.word[Z80_IY] = (uint16_t)(s[15] | (s[16] << 8));
    spec->state.registers.word[Z80_IX] = (uint16_t)(s[17] | (s[18] << 8));
    spec->state.iff1 = spec->state.iff2 = (s[19] & 0x04) ? 1 : 0;
    spec->state.r = s[20];
    spec->state.registers.word[Z80_AF] = (uint16_t)(s[21] | (s[22] << 8));
    spec->state.registers.word[Z80_SP] = (uint16_t)(s[23] | (s[24] << 8));
    spec->state.im = s[25] & 0x03;
    spec->border_color = s[26] & 0x07;
}

// 128K .SNA: 27-byte header, banks 5, 2, n (n = 7FFD & 7) at 0x4000/0x8000/
// 0xC000, then PC, 7FFD, TR-DOS flag, then the remaining banks in ascending
// order (5 of them, or 6 when n is 2 or 5). The PC is stored, not pushed.
static const char *load_sna128(spectrum_t *spec, const uint8_t *s, size_t size) {
    uint8_t p7ffd = s[49181];
    int n = p7ffd & 7;
    int extra = (n == 2 || n == 5) ? 6 : 5;
    if (size != 49183u + (size_t)extra * 16384u) return "Hibás 128K .SNA méret";

    spec_set_model(spec, SPECTRUM_128K);
    spec->port_7ffd = p7ffd;
    spec128_map(spec);
    memcpy(bank128(spec, 5), s + 27, 16384);
    memcpy(bank128(spec, 2), s + 27 + 16384, 16384);
    memcpy(bank128(spec, n), s + 27 + 32768, 16384);
    size_t off = 49183;
    for (int b = 0; b < 8; b++) {
        if (b == 5 || b == 2 || b == n) continue;
        memcpy(bank128(spec, b), s + off, 16384);
        off += 16384;
    }
    sna_registers(spec, s);
    spec->state.pc = (uint16_t)(s[49179] | (s[49180] << 8));
    memset(spec->kbd_rows, 0xFF, sizeof(spec->kbd_rows));
    return NULL;
}

static void put16(uint8_t *d, uint16_t v) {
    d[0] = (uint8_t)v;
    d[1] = (uint8_t)(v >> 8);
}

size_t spectrum_save_sna(const spectrum_t *spec, uint8_t *out) {
    const Z80_STATE *z = &spec->state;
    if (!spec->memory || emu_machine_ram_owner() != EMU_OWNER_SPECTRUM) return 0;
    out[0] = (uint8_t)z->i;
    put16(out + 1, z->alternates[Z80_HL]);
    put16(out + 3, z->alternates[Z80_DE]);
    put16(out + 5, z->alternates[Z80_BC]);
    put16(out + 7, z->alternates[Z80_AF]);
    put16(out + 9, z->registers.word[Z80_HL]);
    put16(out + 11, z->registers.word[Z80_DE]);
    put16(out + 13, z->registers.word[Z80_BC]);
    put16(out + 15, z->registers.word[Z80_IY]);
    put16(out + 17, z->registers.word[Z80_IX]);
    out[19] = z->iff1 ? 0x04 : 0x00;
    out[20] = (uint8_t)z->r;
    put16(out + 21, z->registers.word[Z80_AF]);
    uint16_t sp = z->registers.word[Z80_SP];
    out[25] = (uint8_t)z->im;
    out[26] = spec->border_color;

    if (spec->model == SPECTRUM_48K) {
        sp = (uint16_t)(sp - 2);
        if (sp < 0x4000 || sp == 0xFFFF) return 0;
        put16(out + 23, sp);
        memcpy(out + 27, &spec->memory[0x4000], 49152);
        put16(out + 27 + (sp - 0x4000), (uint16_t)z->pc);
        return 49179;
    }

    int n = spec->port_7ffd & 7;
    put16(out + 23, sp);
    memcpy(out + 27, spec->memory + 5 * 16384, 16384);
    memcpy(out + 27 + 16384, spec->memory + 2 * 16384, 16384);
    memcpy(out + 27 + 32768, spec->memory + n * 16384, 16384);
    put16(out + 49179, (uint16_t)z->pc);
    out[49181] = spec->port_7ffd;
    out[49182] = 0;
    size_t off = 49183;
    for (int b = 0; b < 8; b++) {
        if (b == 5 || b == 2 || b == n) continue;
        memcpy(out + off, spec->memory + b * 16384, 16384);
        off += 16384;
    }
    return off;
}

const char *spectrum_load_snapshot(spectrum_t *spec, const uint8_t *data, size_t size, bool is_sna) {
    zxtape_eject();
    autotype_pos = -1;
    if (!is_sna) return spectrum_load_z80(spec, data, size);
    if (size == 49179) {
        spec_set_model(spec, SPECTRUM_48K);
        spectrum_load_sna(spec, data, size);
        return NULL;
    }
    if (size == 131103 || size == 147487) return load_sna128(spec, data, size);
    return "Hibás .SNA méret";
}
