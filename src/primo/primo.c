// Microkey Primo A-64 / B-64 emulation.
// Hardware description (memory map, I/O ports, keyboard matrix, .ptp/.pp
// formats) after MAME: src/mame/microkey/primo.cpp, primo_m.cpp and
// src/lib/formats/primoptp.cpp (BSD-3-Clause, Krzysztof Strzecha).

#include "primo.h"
#include "z80emu.h"
#include "z80bus.h"
#include "emu_mem.h"
#include "sysrom.h"
#include "beeper.h"
#include "commander.h"

#include <string.h>

#define PRIMO_CLOCK            2500000
#define PRIMO_CYCLES_PER_FRAME (PRIMO_CLOCK / 50)          // 50000
#define PRIMO_VBLANK_CYCLES    (PRIMO_CLOCK / 400)         // 2.5 ms
#define PRIMO_TURBO_FRAMES     8   // frames per TVC frame while the tape plays

// Video RAM (A-64/B-64): primary page 0xE800, secondary 0xC800
#define PRIMO_VRAM_PRIMARY   0xE800
#define PRIMO_VRAM_SECONDARY 0xC800

#define FB_STRIDE 128
#define FB_TOP    24   // (240 - 192) / 2

typedef struct {
    z80_bus_t bus;          // must be first (z80emu context)
    Z80_STATE cpu;
    uint8_t *mem;           // 64 kB: ROM 0x0000-0x3FFF, RAM 0x4000-0xFFFF
    bool nmi_enabled;
    uint16_t vram;
    beeper_t beeper;
    uint32_t *audio;        // audio buffer of the current frame (or NULL)
    uint32_t frame_start;   // absolute CPU cycle of the current frame start
    uint64_t keys;          // pressed Primo keys (bit n = key n, see keymap)
} primo_t;

static primo_t pr;
static bool ready = false;
static bool lock_latched = true;

// -----------------------------------------------------------------------------
// Virtual tape (.ptp). The signal is generated on the fly as the primotools
// ptp2wav converter (github.com/vargaviktor/primotools, linked from
// primo.homeserver.hu) and MAME's primoptp.cpp do:
//   per file:  0.25 s silence, 512 x 0xAA file sync,
//   per block: 96 x 0xFF + 3 x 0xD3 block sync, then the block data,
//   the file ends with its 0xAA (closing) block, then 0.25 s silence.
// Bits MSB first; "1" = 312 us high + 312 us low, "0" = 936 us + 936 us.
// PTP layout: file = [0xFF][size lo][size hi] (size includes these 3 bytes),
// then blocks [0x55 normal | 0xAA closing][len lo][len hi][len bytes].
// The tape only runs while the Primo waits for the tape input (LOAD), so there
// is no need to press "play" at the right moment. The keyboard is on the same
// ports (bit 0), so a read alone does not mean LOAD: the ROM polls one port
// ~1500 times per frame for the tape, the keyboard scan steps through all 64
// (at most ~120 repeated reads per frame).
// -----------------------------------------------------------------------------
#define TAPE_BIT1_HALF  780     // 312 us at 2.5 MHz
#define TAPE_BIT0_HALF  2340    // 936 us
#define TAPE_PAUSE      625000  // 0.25 s
#define TAPE_POLL_START 400     // repeated reads of one port in a frame: LOAD
#define TAPE_POLL_STOP  150     // fewer: LOAD is over

enum { TP_IDLE, TP_PAUSE_PRE, TP_FILE_PILOT, TP_BLOCK_PILOT, TP_BLOCK_SYNC, TP_BLOCK_DATA,
       TP_PAUSE_POST, TP_END };

typedef struct {
    const uint8_t *data;
    uint32_t size;
    bool loaded, playing;
    int polls;              // repeated reads of one port in this frame
    uint8_t last_port;
    uint32_t origin;        // absolute CPU cycle where tape time 0 is
    uint32_t paused_at;     // tape time when paused
    uint32_t seg_end;       // tape time where the current segment ends
    uint8_t level;          // 0: zero/low (input bit set), 1: high

    // generator
    int phase;
    uint32_t file_pos;      // offset of the current file in data
    uint32_t file_end;
    uint32_t block_pos, block_end;
    uint8_t block_id;
    int count;              // bytes left in the current sync field
    uint8_t byte;
    int bit;                // 7..0
    int half;               // 0: high half, 1: low half
} tape_t;

static tape_t tape;

// Load the next byte to send; returns false when a pause (or the end) follows
static bool tape_next_byte(void) {
    for (;;) {
        switch (tape.phase) {
            case TP_FILE_PILOT:
                if (tape.count-- > 0) { tape.byte = 0xAA; return true; }
                tape.block_pos = tape.file_pos + 3;
                tape.block_id = 0;
                tape.phase = TP_BLOCK_PILOT;
                tape.count = 96;
                continue;
            case TP_BLOCK_PILOT:
                if (tape.block_id == 0xAA || tape.block_pos + 3 > tape.file_end) {
                    tape.phase = TP_PAUSE_POST;     // file done
                    return false;
                }
                if (tape.count-- > 0) { tape.byte = 0xFF; return true; }
                tape.phase = TP_BLOCK_SYNC;
                tape.count = 3;
                continue;
            case TP_BLOCK_SYNC:
                if (tape.count-- > 0) { tape.byte = 0xD3; return true; }
                {
                    tape.block_id = tape.data[tape.block_pos];
                    uint32_t bsize = tape.data[tape.block_pos + 1] | (tape.data[tape.block_pos + 2] << 8);
                    tape.block_pos += 3;
                    tape.block_end = tape.block_pos + bsize;
                    if (tape.block_end > tape.file_end) tape.block_end = tape.file_end;
                }
                tape.phase = TP_BLOCK_DATA;
                continue;
            case TP_BLOCK_DATA:
                if (tape.block_pos < tape.block_end) { tape.byte = tape.data[tape.block_pos++]; return true; }
                tape.phase = TP_BLOCK_PILOT;
                tape.count = 96;
                continue;
            default:
                return false;
        }
    }
}

// Advance to the next segment (half bit or pause); sets level, returns duration
static uint32_t tape_next_segment(void) {
    if (tape.phase == TP_PAUSE_PRE) {
        uint32_t fsize = tape.data[tape.file_pos + 1] | (tape.data[tape.file_pos + 2] << 8);
        tape.file_end = tape.file_pos + fsize;
        if (fsize < 3 || tape.file_end > tape.size) tape.file_end = tape.size;
        tape.phase = TP_FILE_PILOT;
        tape.count = 512;
        tape.bit = -1;
        tape.half = 1;
        tape.level = 0;
        return TAPE_PAUSE;
    }
    if (tape.phase == TP_PAUSE_POST) {
        tape.file_pos = tape.file_end;      // next file (if any)
        tape.phase = (tape.file_pos + 3 <= tape.size) ? TP_PAUSE_PRE : TP_END;
        tape.level = 0;
        return TAPE_PAUSE;
    }
    if (tape.phase == TP_END || tape.phase == TP_IDLE) {
        tape.level = 0;
        return 0xFFFFFFFFu / 2;
    }
    if (tape.half == 1) {           // start the next bit
        if (tape.bit <= 0) {
            if (!tape_next_byte()) return tape_next_segment(); // pause follows
            tape.bit = 8;
        }
        tape.bit--;
        tape.half = 0;
        tape.level = 1;
    } else {
        tape.half = 1;
        tape.level = 0;
    }
    return ((tape.byte >> tape.bit) & 1) ? TAPE_BIT1_HALF : TAPE_BIT0_HALF;
}

static void tape_rewind(void) {
    tape.phase = TP_PAUSE_PRE;
    tape.file_pos = 0;
    tape.playing = false;
    tape.paused_at = 0;
    tape.seg_end = tape_next_segment();
}

// Tape input level at absolute CPU cycle `now` (1 = input bit set)
static uint8_t tape_input(uint32_t now, uint8_t port) {
    if (!tape.loaded) return 1;
    if (port == tape.last_port) tape.polls++;
    tape.last_port = port;
    if (!tape.playing) {
        if (tape.polls < TAPE_POLL_START) return 1;
        tape.playing = true;
        tape.origin = now - tape.paused_at;
    }
    uint32_t t = now - tape.origin;
    while (t >= tape.seg_end) {
        uint32_t d = tape_next_segment();
        if (d >= 0xFFFFFFFFu / 2) { tape.seg_end = 0xFFFFFFFFu; break; }
        tape.seg_end += d;
    }
    return tape.level ? 0 : 1;
}

static void tape_end_frame(uint32_t now) {
    if (tape.playing && tape.polls < TAPE_POLL_STOP) {
        tape.playing = false;
        tape.paused_at = now - tape.origin;
    }
    tape.polls = 0;
}

static bool tape_running(void) {
    return tape.loaded && tape.playing && tape.phase != TP_END;
}

// -----------------------------------------------------------------------------
// I/O
// -----------------------------------------------------------------------------
static uint8_t primo_in(z80_bus_t *bus, uint16_t port) {
    primo_t *p = (primo_t *)bus;
    uint8_t lo = port & 0xFF;
    if (lo < 0x40) {
        uint8_t data = 0;
        if (bus->in_cycles < PRIMO_VBLANK_CYCLES) data |= 0x20;            // VBLANK
        if (tape_input(p->frame_start + (uint32_t)bus->in_cycles, lo)) data |= 0x04;
        if ((p->keys >> (lo & 0x3F)) & 1) data |= 0x01;                    // key
        return data;
    }
    if (lo < 0x80) return 0x00; // B models: serial bus / joystick (not connected)
    return 0xFF;
}

static void primo_out(z80_bus_t *bus, uint16_t port, uint8_t val, int cycles) {
    primo_t *p = (primo_t *)bus;
    if ((port & 0xFF) < 0x40) {
        p->nmi_enabled = (val & 0x80) != 0;
        p->vram = (val & 0x08) ? PRIMO_VRAM_PRIMARY : PRIMO_VRAM_SECONDARY;
        beeper_set(&p->beeper, p->audio, cycles, PRIMO_CYCLES_PER_FRAME, (val >> 4) & 1);
    }
}

// -----------------------------------------------------------------------------
// Keyboard: Primo key index (port offset 0x00-0x3F) for TVC matrix positions
// -----------------------------------------------------------------------------
enum {
    PK_Y = 0, PK_UP = 1, PK_S = 2, PK_SHIFT = 3, PK_E = 4, PK_UPPER = 5, PK_W = 6, PK_CTR = 7,
    PK_D = 8, PK_3 = 9, PK_X = 10, PK_2 = 11, PK_Q = 12, PK_1 = 13, PK_A = 14, PK_DOWN = 15,
    PK_C = 16, PK_F = 18, PK_R = 20, PK_T = 22, PK_7 = 23, PK_H = 24, PK_SPACE = 25,
    PK_B = 26, PK_6 = 27, PK_G = 28, PK_5 = 29, PK_V = 30, PK_4 = 31,
    PK_N = 32, PK_8 = 33, PK_Z = 34, PK_MINUS = 35, PK_U = 36, PK_0 = 37, PK_J = 38, PK_HOME = 39,
    PK_L = 40, PK_II = 41, PK_K = 42, PK_STOP = 43, PK_M = 44, PK_9 = 45, PK_I = 46, PK_COMMA = 47,
    PK_UE = 48, PK_QUOTE = 49, PK_P = 50, PK_UEE = 51, PK_O = 52, PK_CLS = 53, PK_RETURN = 55,
    PK_LEFT = 57, PK_EE = 58, PK_OEE = 59, PK_AA = 60, PK_RIGHT = 61, PK_OE = 62, PK_BRK = 63,
};

typedef struct { uint8_t row, mask, key; } keymap_t;

static const keymap_t primo_keymap[] = {
    // digits
    {0, 0x40, PK_1}, {0, 0x04, PK_2}, {0, 0x02, PK_3}, {0, 0x80, PK_4}, {0, 0x01, PK_5},
    {0, 0x10, PK_6}, {1, 0x80, PK_7}, {1, 0x02, PK_8}, {1, 0x04, PK_9}, {0, 0x08, PK_0},
    // letters (by label; QWERTZ on both machines)
    {2, 0x40, PK_Q}, {2, 0x04, PK_W}, {2, 0x02, PK_E}, {2, 0x80, PK_R}, {2, 0x01, PK_T},
    {2, 0x10, PK_Z}, {3, 0x80, PK_U}, {3, 0x02, PK_I}, {3, 0x04, PK_O}, {3, 0x40, PK_P},
    {4, 0x40, PK_A}, {4, 0x04, PK_S}, {4, 0x02, PK_D}, {4, 0x80, PK_F}, {4, 0x01, PK_G},
    {4, 0x10, PK_H}, {5, 0x80, PK_J}, {5, 0x02, PK_K}, {5, 0x04, PK_L},
    {6, 0x40, PK_Y}, {6, 0x04, PK_X}, {6, 0x02, PK_C}, {6, 0x80, PK_V}, {6, 0x01, PK_B},
    {6, 0x10, PK_N}, {7, 0x80, PK_M},
    // Hungarian letters
    {1, 0x40, PK_OE}, {1, 0x08, PK_UE}, {0, 0x20, PK_II}, {3, 0x08, PK_OEE},
    {5, 0x08, PK_AA}, {5, 0x40, PK_EE}, {5, 0x20, PK_UEE},
    // control keys
    {5, 0x10, PK_RETURN}, {7, 0x20, PK_SPACE}, {5, 0x01, PK_CLS}, {6, 0x08, PK_SHIFT},
    {7, 0x10, PK_CTR}, {7, 0x01, PK_UPPER}, {7, 0x08, PK_BRK},
    {7, 0x02, PK_COMMA}, {7, 0x04, PK_STOP}, {7, 0x40, PK_MINUS}, {4, 0x20, PK_HOME},
    // built-in and external joystick -> cursor keys, FIRE -> SPACE
    {8, 0x02, PK_UP}, {8, 0x04, PK_DOWN}, {8, 0x40, PK_LEFT}, {8, 0x20, PK_RIGHT}, {8, 0x08, PK_SPACE},
    {9, 0x02, PK_UP}, {9, 0x04, PK_DOWN}, {9, 0x40, PK_LEFT}, {9, 0x20, PK_RIGHT}, {9, 0x08, PK_SPACE},
};

static uint64_t map_keys(const uint8_t *m) {
    uint64_t k = 0;
    for (size_t i = 0; i < sizeof(primo_keymap) / sizeof(primo_keymap[0]); i++) {
        if (m[primo_keymap[i].row] & primo_keymap[i].mask) k |= 1ull << primo_keymap[i].key;
    }
    return k;
}

// -----------------------------------------------------------------------------
// Video: 256x192, 1 bit per pixel (MSB left) -> TVC overlay, white on black
// -----------------------------------------------------------------------------
static uint32_t pix_lut[256]; // one Primo byte -> 4 overlay bytes (8 pixels)

static void build_lut(void) {
    for (int b = 0; b < 256; b++) {
        uint8_t out[4];
        for (int j = 0; j < 4; j++) {
            uint8_t p0 = (b & (0x80 >> (2 * j))) ? 15 : 0;
            uint8_t p1 = (b & (0x40 >> (2 * j))) ? 15 : 0;
            out[j] = (uint8_t)((p0 << 4) | p1);
        }
        memcpy(&pix_lut[b], out, 4);
    }
}

static void render(uint8_t *fb) {
    const uint8_t *v = pr.mem + pr.vram;
    for (int y = 0; y < 192; y++) {
        uint32_t *dst = (uint32_t *)(fb + (FB_TOP + y) * FB_STRIDE);
        for (int x = 0; x < 32; x++) dst[x] = pix_lut[*v++];
    }
}

static void draw_border(uint8_t *fb) {
    memset(fb, 0, 240 * FB_STRIDE);
}

// -----------------------------------------------------------------------------
static const char *const primo_rom_names[] = { "primo.rom", "primob64.rom", "primoa64.rom", NULL };

const char *primo_start(uint8_t *fb0, uint8_t *fb1) {
    ready = false;
    memset(&pr, 0, sizeof(pr));
    pr.mem = emu_machine_ram();
    // another machine ran meanwhile: its tape may have replaced ours in PSRAM
    if (emu_machine_ram_owner() != EMU_OWNER_PRIMO) tape.loaded = false;
    emu_machine_ram_claim(EMU_OWNER_PRIMO);
    memset(pr.mem, 0, 0x10000);

    const char *err = sysrom_load(primo_rom_names, pr.mem, 0x4000);
    if (err) return err;

    z80bus_map(&pr.bus, 0x0000, 0x4000, pr.mem, NULL);                  // ROM
    z80bus_map(&pr.bus, 0x4000, 0xC000, pr.mem + 0x4000, pr.mem + 0x4000); // 48 kB RAM
    pr.bus.in = primo_in;
    pr.bus.out = primo_out;
    pr.vram = PRIMO_VRAM_PRIMARY;
    Z80Reset(&pr.cpu);

    build_lut();
    if (fb0) draw_border(fb0);
    if (fb1) draw_border(fb1);
    if (tape.loaded) tape_rewind();
    lock_latched = true;
    ready = true;
    return NULL;
}

bool primo_is_ready(void) {
    return ready;
}

static void run_one_frame(uint32_t *audio) {
    pr.audio = audio;
    if (pr.nmi_enabled) Z80NonMaskableInterrupt(&pr.cpu, &pr);
    int done = Z80Emulate(&pr.cpu, PRIMO_CYCLES_PER_FRAME, &pr);
    beeper_end_frame(&pr.beeper, audio, PRIMO_CYCLES_PER_FRAME);
    pr.frame_start += (uint32_t)done;
    tape_end_frame(pr.frame_start);
}

void primo_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix) {
    // LOCK (row 6, bit 5): program loader
    if (tvc_matrix[6] & 0x20) {
        if (!lock_latched) {
            lock_latched = true;
            commander_open_mode(COMMANDER_MODE_PRIMO);
            return;
        }
    } else {
        lock_latched = false;
    }
    if (!ready) return;

    pr.keys = map_keys(tvc_matrix);

    // While the tape is being read, run several Primo frames per TVC frame
    // (silently) so that loading takes a fraction of the real tape time.
    for (int i = 1; i < PRIMO_TURBO_FRAMES && tape_running(); i++) {
        run_one_frame(NULL);
    }
    run_one_frame(audio_buf);
    render(fb);
}

// -----------------------------------------------------------------------------
const char *primo_insert_tape(const uint8_t *ptp, size_t size) {
    // Validate the file chain: [0xFF][size lo][size hi] blocks...
    uint32_t pos = 0;
    int files = 0;
    while (pos + 3 <= size && ptp[pos] == 0xFF) {
        uint32_t fsize = ptp[pos + 1] | (ptp[pos + 2] << 8);
        if (fsize < 3 || pos + fsize > size) break;
        // blocks: 0x55 / 0xAA + length
        uint32_t b = pos + 3;
        while (b + 3 <= pos + fsize) {
            if (ptp[b] != 0x55 && ptp[b] != 0xAA) return "Hibás .PTP blokk";
            b += 3 + (ptp[b + 1] | (ptp[b + 2] << 8));
        }
        pos += fsize;
        files++;
    }
    if (files == 0) return "Hibás .PTP fájl";
    if (!ready) {                               // the ROM was missing at the start
        const char *err = primo_start(NULL, NULL);
        if (err) return err;
    }

    memset(&tape, 0, sizeof(tape));
    tape.data = ptp;
    tape.size = pos;
    tape.loaded = true;
    tape_rewind();
    return NULL;
}

// .PRI (.PRG) -> .PTP, as the pri2ptp tool of primotools does it:
// PRI records: D1 / D5 / D7 / D9 [load addr][byte count][data] (BASIC
// program / screen / BASIC data / machine code), C3 [start addr] (machine
// code end), C9 (BASIC end). Tape blocks: 0x55 [len] [F1|F5|F7|F9][block no
// (BCD)][addr][count (0 = 256)][data][CRC], name block 0x83, closing block
// 0xAA [B9 + start address | B1/B5/B7]. CRC: low byte of the sum of block
// number, address, count and data.
static uint8_t bcd(uint8_t x) {
    return (uint8_t)(((x / 10) % 10) << 4 | (x % 10));
}

const char *primo_pri_to_ptp(const uint8_t *pri, size_t size, const char *name,
                             uint8_t *out, size_t out_max, size_t *out_size) {
    size_t o = 0, i = 0;
    uint8_t blknum = 1, last_type = 0xD1;
#define PUT(x) do { if (o >= out_max) return "Túl nagy .PRI fájl"; out[o++] = (uint8_t)(x); } while (0)

    PUT(0xFF); PUT(0); PUT(0);                       // file header, size patched later
    size_t nlen = strlen(name);
    if (nlen > 16) nlen = 16;
    PUT(0x55); PUT(4 + nlen); PUT(0);                // name block
    PUT(0x83); PUT(0x00); PUT(nlen);
    uint16_t crc = (uint16_t)nlen;
    for (size_t k = 0; k < nlen; k++) {
        uint8_t c = (uint8_t)name[k];
        if (c >= 'a' && c <= 'z') c -= 32;
        PUT(c);
        crc += c;
    }
    PUT(crc & 0xFF);

    for (;;) {
        if (i >= size) return "Hibás .PRI (nincs vége)";
        uint8_t type = pri[i++];
        if (type == 0xD1 || type == 0xD5 || type == 0xD7 || type == 0xD9) {
            if (i + 4 > size) return "Hibás .PRI rekord";
            uint16_t addr = pri[i] | (pri[i + 1] << 8);
            uint32_t count = pri[i + 2] | (pri[i + 3] << 8);
            i += 4;
            if (i + count > size) return "Hibás .PRI rekord";
            last_type = type;
            while (count > 0) {
                uint32_t n = count > 256 ? 256 : count;
                PUT(0x55); PUT((6 + n) & 0xFF); PUT((6 + n) >> 8);
                PUT(type + 0x20);                    // F1 / F5 / F7 / F9
                uint8_t bn = bcd(blknum++);
                PUT(bn); PUT(addr & 0xFF); PUT(addr >> 8); PUT(n & 0xFF);
                crc = (uint16_t)(bn + (addr & 0xFF) + (addr >> 8) + (n & 0xFF));
                for (uint32_t k = 0; k < n; k++) { PUT(pri[i]); crc += pri[i]; i++; }
                PUT(crc & 0xFF);
                addr = (uint16_t)(addr + n);
                count -= n;
            }
        } else if (type == 0xC3) {                   // machine code end + start address
            if (i + 2 > size) return "Hibás .PRI vége";
            uint16_t start = pri[i] | (pri[i + 1] << 8);
            uint8_t bn = bcd(blknum);
            PUT(0xAA); PUT(5); PUT(0);
            PUT(0xB9); PUT(bn); PUT(start & 0xFF); PUT(start >> 8);
            PUT((bn + (start & 0xFF) + (start >> 8)) & 0xFF);
            break;
        } else if (type == 0xC9) {                   // BASIC / screen / data end
            uint8_t bn = bcd(blknum);
            PUT(0xAA); PUT(3); PUT(0);
            PUT(last_type - 0x20);                   // B1 / B5 / B7
            PUT(bn); PUT(bn);
            break;
        } else {
            return "Ismeretlen .PRI rekord";
        }
    }
    if (o > 0xFFFF) return "Túl nagy .PRI fájl";
    out[1] = o & 0xFF;
    out[2] = (uint8_t)(o >> 8);
    *out_size = o;
    return NULL;
#undef PUT
}

const char *primo_quickload(const uint8_t *pp, size_t size) {
    if (!ready) return "A Primo nem fut";
    if (size < 5) return "Hibás .PP fájl";
    // As MAME's setup_pp(): data goes to the start address, PC = start address
    uint16_t start = pp[2] | (pp[3] << 8);
    if (start < 0x4000 || start + (size - 4) > 0x10000) return "Hibás .PP cím";
    memcpy(pr.mem + start, pp + 4, size - 4);
    pr.cpu.pc = start;
    return NULL;
}
