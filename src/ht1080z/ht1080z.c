// HT-1080Z (TRS-80 Model I / System-80 compatible) emulation.
// Hardware description (memory map, keyboard matrix at 0x3800, port 0xFF,
// screen layout, .cas tape signal) after MAME: src/mame/trs/trs80.cpp,
// trs80_m.cpp, trs80_v.cpp and src/lib/formats/trs_cas.cpp (BSD-3-Clause).

#include "ht1080z.h"
#include "z80emu.h"
#include "z80bus.h"
#include "emu_mem.h"
#include "sysrom.h"
#include "beeper.h"
#include "commander.h"

#include <string.h>

extern const uint8_t sinclair_48k_rom[]; // fallback font

#define HT_CLOCK            1746667                 // 10.48 MHz / 6
#define HT_CYCLES_PER_FRAME (HT_CLOCK / 50)         // 34933
#define HT_TURBO_FRAMES     8                       // while the tape motor runs

#define HT_ROM_SIZE   0x3800
#define HT_CHR_SIZE   0x0800
#define HT_VRAM       0x3C00

#define FB_STRIDE 128
#define FB_TOP    24        // 16 rows x 12 lines = 192, centred in 240

typedef struct {
    z80_bus_t bus;          // must be first (z80emu context)
    Z80_STATE cpu;
    uint8_t *mem;           // 64 kB address space image (ROM, video RAM, RAM)
    uint8_t io_page[Z80BUS_PAGE_SIZE];  // 0x3400-0x37FF: ROM + memory-mapped I/O
    uint8_t kbd_page[Z80BUS_PAGE_SIZE]; // 0x3800-0x3BFF: keyboard matrix
    uint8_t rows[8];        // pressed keys per TRS-80 keyboard row
    bool wide;              // 32 characters per line (port 0xFF bit 3)
    beeper_t beeper;
    uint32_t *audio;
    uint32_t frame_start;   // absolute CPU cycle of the current frame start
} ht_t;

static ht_t ht;
static bool ready = false;
static bool have_chargen = false;
static bool lock_latched = true;
static uint8_t chargen[HT_CHR_SIZE];

// -----------------------------------------------------------------------------
// Virtual tape (.cas, Level II 500 baud), as MAME's trs_cas.cpp builds it:
// every byte is 8 x (clock cycle + data cycle), each cycle 1 ms with a
// high-low pulse at 38/44 ms if it carries a 1. The ROM polls a latch (port
// 0xFF bit 7) that a falling edge sets and any write to port 0xFF clears.
// The tape runs while the cassette motor relay (port 0xFF bit 2) is on.
// -----------------------------------------------------------------------------
typedef struct {
    const uint8_t *data;
    uint32_t size;
    bool loaded, motor, latch;
    uint32_t origin;        // absolute CPU cycle where tape time 0 is
    uint32_t paused_at;     // tape time while the motor is off
    uint32_t cycle;         // index of the next 1 ms tape cycle
    bool done;
    // generator
    uint32_t byte_pos;
    int half;               // 0..15 within the byte
    int extra;              // pending empty cycles
    bool sync_seen;
} cas_t;

static cas_t tape;

// Is there a pulse in the tape cycle `tape.cycle`? Advances the generator.
static bool cas_next_cycle(bool *pulse) {
    if (tape.extra > 0) {
        tape.extra--;
        *pulse = false;
        return true;
    }
    if (tape.byte_pos >= tape.size) return false;
    uint8_t b = tape.data[tape.byte_pos];
    if ((tape.half & 1) == 0) *pulse = true;                     // clock
    else *pulse = (b >> (7 - (tape.half >> 1))) & 1;             // data
    if (++tape.half == 16) {
        tape.half = 0;
        if (!tape.sync_seen && b == 0xA5) {
            tape.sync_seen = true;
            tape.extra = 1;          // 1 ms silence while the ROM is busy
        }
        if (++tape.byte_pos >= tape.size) tape.extra += 2; // end of tape
    }
    return true;
}

// Tape time (CPU cycles) of the pulse in tape cycle n
static inline uint32_t cas_pulse_time(uint32_t n) {
    return (uint32_t)(((uint64_t)n * 44u + 38u) * HT_CLOCK / 44000u);
}

static void cas_advance(uint32_t now) {
    if (!tape.loaded || !tape.motor || tape.done) return;
    uint32_t t = now - tape.origin;
    while (cas_pulse_time(tape.cycle) <= t) {
        bool pulse;
        if (!cas_next_cycle(&pulse)) {
            tape.done = true;
            break;
        }
        if (pulse) tape.latch = true;
        tape.cycle++;
    }
}

static void cas_set_motor(bool on, uint32_t now) {
    if (on == tape.motor) return;
    if (on) {
        tape.origin = now - tape.paused_at;
    } else {
        cas_advance(now);
        tape.paused_at = now - tape.origin;
    }
    tape.motor = on;
}

static void cas_rewind(void) {
    tape.cycle = 0;
    tape.byte_pos = 0;
    tape.half = 0;
    tape.extra = 0;
    tape.sync_seen = false;
    tape.paused_at = 0;
    tape.done = false;
    tape.latch = false;
    tape.motor = false;
}

// -----------------------------------------------------------------------------
// I/O (System-80 / HT-1080Z port map)
// -----------------------------------------------------------------------------
static uint8_t ht_in(z80_bus_t *bus, uint16_t port) {
    ht_t *h = (ht_t *)bus;
    if ((port & 0xFF) == 0xFF) {
        cas_advance(h->frame_start + (uint32_t)bus->in_cycles);
        return (h->wide ? 0x00 : 0x40) | (tape.latch ? 0x80 : 0x00) | 0x3F;
    }
    return 0xFF;
}

static void ht_out(z80_bus_t *bus, uint16_t port, uint8_t val, int cycles) {
    ht_t *h = (ht_t *)bus;
    if ((port & 0xFF) == 0xFF) {
        uint32_t now = h->frame_start + (uint32_t)cycles;
        cas_advance(now);
        tape.latch = false;
        cas_set_motor((val & 0x04) != 0, now);
        h->wide = (val & 0x08) != 0;
        // System-80 speaker: the cassette output bits, while the relay is off
        if (!(val & 0x04)) beeper_set(&h->beeper, h->audio, cycles, HT_CYCLES_PER_FRAME, (val & 3) == 1);
    }
}

// -----------------------------------------------------------------------------
// Keyboard: 8 rows at 0x3800 (address bit n selects row n, rows are ORed)
// -----------------------------------------------------------------------------
typedef struct { uint8_t row, mask, ht_row, ht_bit; } keymap_t;

static const keymap_t ht_keymap[] = {
    // letters: TRS-80 row 0 = @ A B C D E F G, 1 = H..O, 2 = P..W, 3 = X Y Z
    {4, 0x40, 0, 1}, {6, 0x01, 0, 2}, {6, 0x02, 0, 3}, {4, 0x02, 0, 4}, {2, 0x02, 0, 5},  // A B C D E
    {4, 0x80, 0, 6}, {4, 0x01, 0, 7}, {4, 0x10, 1, 0}, {3, 0x02, 1, 1}, {5, 0x80, 1, 2},  // F G H I J
    {5, 0x02, 1, 3}, {5, 0x04, 1, 4}, {7, 0x80, 1, 5}, {6, 0x10, 1, 6}, {3, 0x04, 1, 7},  // K L M N O
    {3, 0x40, 2, 0}, {2, 0x40, 2, 1}, {2, 0x80, 2, 2}, {4, 0x04, 2, 3}, {2, 0x01, 2, 4},  // P Q R S T
    {3, 0x80, 2, 5}, {6, 0x80, 2, 6}, {2, 0x04, 2, 7}, {6, 0x04, 3, 0}, {6, 0x40, 3, 1},  // U V W X Y
    {2, 0x10, 3, 2}, {2, 0x20, 0, 0},                                                      // Z @
    // digits: row 4 = 0..7, row 5 = 8 9
    {0, 0x08, 4, 0}, {0, 0x40, 4, 1}, {0, 0x04, 4, 2}, {0, 0x02, 4, 3}, {0, 0x80, 4, 4},
    {0, 0x01, 4, 5}, {0, 0x10, 4, 6}, {1, 0x80, 4, 7}, {1, 0x02, 5, 0}, {1, 0x04, 5, 1},
    // row 5: : ; , - . /
    {2, 0x08, 5, 3}, {7, 0x02, 5, 4}, {7, 0x40, 5, 5}, {7, 0x04, 5, 6},
    // row 6: ENTER CLEAR BREAK UP DOWN LEFT RIGHT SPACE
    {5, 0x10, 6, 0}, {7, 0x10, 6, 1}, {7, 0x08, 6, 2}, {5, 0x01, 6, 5}, {7, 0x20, 6, 7},
    // joysticks -> arrows, FIRE -> SPACE
    {8, 0x02, 6, 3}, {8, 0x04, 6, 4}, {8, 0x40, 6, 5}, {8, 0x20, 6, 6}, {8, 0x08, 6, 7},
    {9, 0x02, 6, 3}, {9, 0x04, 6, 4}, {9, 0x40, 6, 5}, {9, 0x20, 6, 6}, {9, 0x08, 6, 7},
    // row 7: SHIFT
    {6, 0x08, 7, 0},
};

static void update_keyboard(const uint8_t *m) {
    memset(ht.rows, 0, sizeof(ht.rows));
    for (size_t i = 0; i < sizeof(ht_keymap) / sizeof(ht_keymap[0]); i++) {
        if (m[ht_keymap[i].row] & ht_keymap[i].mask) ht.rows[ht_keymap[i].ht_row] |= 1u << ht_keymap[i].ht_bit;
    }
    for (int a = 0; a < 256; a++) {
        uint8_t v = 0;
        for (int r = 0; r < 8; r++) if (a & (1 << r)) v |= ht.rows[r];
        for (int mirror = 0; mirror < 4; mirror++) ht.kbd_page[mirror * 256 + a] = v;
    }
}

// -----------------------------------------------------------------------------
// Video: 64x16 characters of 6x12 pixels -> 4-pixel cells (32 cols: 8-pixel)
// -----------------------------------------------------------------------------
// Glyph row bits (b7..b3 = 5 pixels + 1 blank) -> 4 pixels: b7, b6|b5, b4, b3
static inline uint8_t glyph4(uint8_t g) {
    return (uint8_t)(((g >> 7) & 1) << 3 | (((g >> 6) | (g >> 5)) & 1) << 2 | ((g >> 4) & 1) << 1 | ((g >> 3) & 1));
}
// -> 8 pixels (32-column mode): columns 0 0 1 2 3 3 4 blank
static inline uint8_t glyph8(uint8_t g) {
    uint8_t c0 = (g >> 7) & 1, c1 = (g >> 6) & 1, c2 = (g >> 5) & 1, c3 = (g >> 4) & 1, c4 = (g >> 3) & 1;
    return (uint8_t)(c0 << 7 | c0 << 6 | c1 << 5 | c2 << 4 | c3 << 3 | c3 << 2 | c4 << 1);
}

static uint8_t glyph_row(uint8_t chr, int ra) {
    if (chr & 0x80) {                       // 2x3 block graphics
        int bit = (ra >> 2) * 2;            // rows 0-3, 4-7, 8-11
        uint8_t l = (chr >> bit) & 1, r = (chr >> (bit + 1)) & 1;
        return (uint8_t)((l ? 0xE0 : 0) | (r ? 0x1C : 0)); // 3 + 3 pixels (b7..b2)
    }
    chr &= 0x7F;
    if (have_chargen) return chargen[(chr << 4) | ra];
    // Fallback: Spectrum ROM font (8x8, glyph in b6..b1), centred in 12 lines
    if (ra < 2 || ra >= 10 || chr < 32) return 0;
    return (uint8_t)(sinclair_48k_rom[0x3D00 + (chr - 32) * 8 + (ra - 2)] << 1);
}

// 3x5 font for the 64-column mode (ASCII 0x20-0x7F): 15 bits per character,
// row 0 in bits 14..12 (left pixel = highest bit)
static const uint16_t font3x5[96] = {
    0x0000, 0x2482, 0x5A00, 0x5F7D, 0x3C9E, 0x52A5, 0x2AAB, 0x2400,
    0x1491, 0x4494, 0x0AA8, 0x05D0, 0x0014, 0x01C0, 0x0002, 0x12A4,
    0x7B6F, 0x2C97, 0x73E7, 0x72CF, 0x5BC9, 0x79CF, 0x79EF, 0x7292,
    0x7BEF, 0x7BCF, 0x0410, 0x0414, 0x1511, 0x0E38, 0x4454, 0x72C2,
    0x7BE7, 0x2BED, 0x6BAE, 0x3923, 0x6B6E, 0x79A7, 0x79A4, 0x396B,
    0x5BED, 0x7497, 0x126A, 0x5BAD, 0x4927, 0x5FED, 0x6B6D, 0x2B6A,
    0x6BA4, 0x2B73, 0x6BAD, 0x388E, 0x7492, 0x5B6F, 0x5B6A, 0x5BFD,
    0x5AAD, 0x5A92, 0x72A7, 0x3493, 0x4889, 0x6496, 0x2A00, 0x0007,
    0x4400, 0x076B, 0x4D6E, 0x0723, 0x176B, 0x05E3, 0x15D2, 0x075E,
    0x4D6D, 0x2092, 0x106A, 0x4BB5, 0x6497, 0x0DED, 0x0D6D, 0x056A,
    0x0D74, 0x0759, 0x0724, 0x068E, 0x2E91, 0x0B6B, 0x0B6A, 0x0B7D,
    0x0A95, 0x0B5E, 0x0EA7, 0x3593, 0x2492, 0x64D6, 0x0780, 0x7FFF,
};

// 64-column mode: 4 pixels per character on the 256-pixel overlay. The
// machine's 5-pixel glyphs squeezed to 4 are unreadable, so characters use
// the 3x5 font above (doubled in height, rows 1-10 of the 12-line cell, one
// blank column); the 2x3 block graphics keep their shape.
static inline uint8_t glyph64(uint8_t chr, int ra) {
    if (chr & 0x80) return glyph4(glyph_row(chr, ra));
    chr &= 0x7F;
    if (chr < 0x20) chr |= 0x40;                // video RAM without bit 6: @ A..Z [ \ ] ^ _
    if (ra < 1 || ra > 10) return 0;
    int row = (ra - 1) >> 1;                    // 0..4
    return (uint8_t)(((font3x5[chr - 0x20] >> ((4 - row) * 3)) & 7) << 1);
}

static void render(uint8_t *fb) {
    const uint8_t *vram = ht.mem + HT_VRAM;
    for (int row = 0; row < 16; row++) {
        for (int ra = 0; ra < 12; ra++) {
            uint8_t *dst = fb + (FB_TOP + row * 12 + ra) * FB_STRIDE;
            if (!ht.wide) {
                for (int col = 0; col < 64; col += 2) {
                    uint8_t a = glyph64(vram[row * 64 + col], ra);
                    uint8_t b = glyph64(vram[row * 64 + col + 1], ra);
                    uint8_t px = (uint8_t)(a << 4 | b);  // 8 pixels
                    for (int j = 0; j < 4; j++) {
                        uint8_t p0 = (px & (0x80 >> (2 * j))) ? 15 : 0;
                        uint8_t p1 = (px & (0x40 >> (2 * j))) ? 15 : 0;
                        *dst++ = (uint8_t)(p0 << 4 | p1);
                    }
                }
            } else {
                for (int col = 0; col < 32; col++) {
                    uint8_t px = glyph8(glyph_row(vram[row * 64 + col * 2], ra));
                    for (int j = 0; j < 4; j++) {
                        uint8_t p0 = (px & (0x80 >> (2 * j))) ? 15 : 0;
                        uint8_t p1 = (px & (0x40 >> (2 * j))) ? 15 : 0;
                        *dst++ = (uint8_t)(p0 << 4 | p1);
                    }
                }
            }
        }
    }
}

// -----------------------------------------------------------------------------
static const char *const ht_rom_names[] = { "ht1080z.rom", "ht1080z2.rom", "sys80.rom", NULL };
static const char *const ht_chr_names[] = { "ht1080z_chr.rom", "ht1080z.z25", "ht1080z2.z25", NULL };

const char *ht1080z_start(uint8_t *fb0, uint8_t *fb1) {
    ready = false;
    memset(&ht, 0, sizeof(ht));
    ht.mem = emu_machine_ram();
    // another machine ran meanwhile: its tape may have replaced ours in PSRAM
    if (emu_machine_ram_owner() != EMU_OWNER_HT1080Z) tape.loaded = false;
    emu_machine_ram_claim(EMU_OWNER_HT1080Z);
    memset(ht.mem, 0, 0x10000);

    const char *err = sysrom_load(ht_rom_names, ht.mem, HT_ROM_SIZE);
    if (err) return err;
    have_chargen = (sysrom_load(ht_chr_names, chargen, HT_CHR_SIZE) == NULL);

    // 0x3400-0x37FF: ROM with the memory-mapped I/O of the Model I
    memcpy(ht.io_page, ht.mem + 0x3400, Z80BUS_PAGE_SIZE);
    memset(ht.io_page + (0x37DE - 0x3400), 0xFF, 0x12);   // UART, printer, FDC: absent
    memset(ht.io_page + (0x37E0 - 0x3400), 0x80, 4);      // interrupt latch: RTC
    memset(ht.io_page + (0x37E8 - 0x3400), 0x30, 4);      // printer: not ready / no paper

    z80bus_map(&ht.bus, 0x0000, 0x3400, ht.mem, NULL);              // ROM
    z80bus_map(&ht.bus, 0x3400, 0x0400, ht.io_page, NULL);
    z80bus_map(&ht.bus, 0x3800, 0x0400, ht.kbd_page, NULL);         // keyboard
    z80bus_map(&ht.bus, 0x3C00, 0x0400, ht.mem + 0x3C00, ht.mem + 0x3C00); // video RAM
    z80bus_map(&ht.bus, 0x4000, 0xC000, ht.mem + 0x4000, ht.mem + 0x4000); // 48 kB RAM
    ht.bus.in = ht_in;
    ht.bus.out = ht_out;
    memset(ht.mem + HT_VRAM, 0x20, 0x400);
    Z80Reset(&ht.cpu);

    if (fb0) memset(fb0, 0, 240 * FB_STRIDE);
    if (fb1) memset(fb1, 0, 240 * FB_STRIDE);
    if (tape.loaded) cas_rewind();
    lock_latched = true;
    ready = true;
    return NULL;
}

bool ht1080z_is_ready(void) {
    return ready;
}

static void run_one_frame(uint32_t *audio) {
    ht.audio = audio;
    Z80Interrupt(&ht.cpu, 0xFF, &ht);      // real-time clock (IM 1)
    int done = Z80Emulate(&ht.cpu, HT_CYCLES_PER_FRAME, &ht);
    beeper_end_frame(&ht.beeper, audio, HT_CYCLES_PER_FRAME);
    ht.frame_start += (uint32_t)done;
}

void ht1080z_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix) {
    // LOCK (row 6, bit 5): program loader
    if (tvc_matrix[6] & 0x20) {
        if (!lock_latched) {
            lock_latched = true;
            commander_open_mode(COMMANDER_MODE_HT1080Z);
            return;
        }
    } else {
        lock_latched = false;
    }
    if (!ready) return;

    update_keyboard(tvc_matrix);
    for (int i = 1; i < HT_TURBO_FRAMES && tape.loaded && tape.motor && !tape.done; i++) {
        run_one_frame(NULL);
    }
    run_one_frame(audio_buf);
    render(fb);
}

// -----------------------------------------------------------------------------
const char *ht1080z_insert_tape(const uint8_t *cas, size_t size) {
    // Level II tape: zero leader bytes, then the 0xA5 sync byte
    size_t i = 0;
    while (i < size && cas[i] == 0x00) i++;
    if (i >= size || cas[i] != 0xA5) return "Nem Level II .CAS fájl";
    if (!ready) {                               // the ROM was missing at the start
        const char *err = ht1080z_start(NULL, NULL);
        if (err) return err;
    }
    memset(&tape, 0, sizeof(tape));
    tape.data = cas;
    tape.size = (uint32_t)size;
    tape.loaded = true;
    cas_rewind();
    return NULL;
}

const char *ht1080z_load_cmd(const uint8_t *cmd, size_t size) {
    if (!ready) return "A HT-1080Z nem fut";
    size_t pos = 0;
    while (pos + 2 <= size) {
        uint8_t type = cmd[pos];
        uint32_t len = cmd[pos + 1];
        pos += 2;
        if (type == 0x01) {                 // load block: addr + data
            if (len < 3) len += 256;        // 0, 1, 2 mean 256, 257, 258
            if (pos + len > size) return "Hibás .CMD fájl";
            uint16_t addr = cmd[pos] | (cmd[pos + 1] << 8);
            for (uint32_t k = 2; k < len; k++) {
                uint16_t a = (uint16_t)(addr + k - 2);
                if (a >= 0x3C00) ht.mem[a] = cmd[pos + k];
            }
        } else if (type == 0x02) {          // transfer address
            if (pos + 2 > size) return "Hibás .CMD fájl";
            ht.cpu.pc = cmd[pos] | (cmd[pos + 1] << 8);
            return NULL;
        } else if (len == 0) {
            len = 256;
        }
        pos += len;
    }
    return "Nincs indítási cím (.CMD)";
}
