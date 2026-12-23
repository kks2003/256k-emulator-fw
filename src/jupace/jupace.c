// Jupiter Ace emulation (see jupace.h).

#include "jupace.h"
#include "z80emu.h"
#include "z80bus.h"
#include "emu_mem.h"
#include "sysrom.h"
#include "beeper.h"
#include "commander.h"

#include <string.h>

#define ACE_CYCLES_PER_LINE  208                // 416 pixel clocks at 6.5 MHz / 2
#define ACE_LINES            312
#define ACE_CYCLES_PER_FRAME (ACE_CYCLES_PER_LINE * ACE_LINES)
#define ACE_IRQ_LINE         248                // vertical sync (MAME: scanline 31*8)
#define ACE_TURBO_FRAMES     8

// Machine RAM layout (emu_mem.h)
#define ACE_ROM_OFF    0x00000  // 8 kB ROM
#define ACE_VRAM_OFF   0x02000  // 1 kB video RAM (0x2000 / 0x2400)
#define ACE_CRAM_OFF   0x02400  // 1 kB character RAM (0x2800 / 0x2C00)
#define ACE_URAM_OFF   0x02800  // 1 kB user RAM (0x3000 .. 0x3FFF, 4x mirrored)
#define ACE_XRAM_OFF   0x10000  // 48 kB expansion RAM (0x4000 .. 0xFFFF)

typedef struct {
    z80_bus_t bus;              // must be first (z80emu context)
    Z80_STATE cpu;
    uint32_t abs_base;          // absolute cycle at the start of the current Z80Emulate run
    int frame_base;             // cycles of this frame before the current run
    beeper_t beeper;
    uint32_t *audio;            // current frame's audio buffer (NULL in turbo)
    uint8_t keys[8];            // half-rows, active low (A8..A15)
} ace_t;

static ace_t ace;
static bool ready = false;
static bool lock_latched = true;

// -----------------------------------------------------------------------------
// Virtual tape: .TAP blocks played as the Ace's tape signal (MAME ace_tap.cpp
// timing, 44.1 kHz samples converted to CPU cycles). The tape time only
// advances while the CPU runs with interrupts disabled (the ROM's tape
// routines), so it waits for LOAD.
// -----------------------------------------------------------------------------
#define S2C(s) ((uint32_t)((s) * 3250000u / 44100u))

static struct {
    const uint8_t *data;
    size_t size;
    bool loaded;
    size_t pos;                 // next block length word
    size_t blk, blk_end;        // current block bytes
    int phase, count, bit;
    uint8_t byte;
    bool high;                  // second half pending
    uint32_t half2;             // its length
    uint32_t time, seg_end;     // tape time (cycles)
    uint8_t level;
    uint32_t last_abs;
} tape;

enum { T_GAP, T_PILOT, T_SYNC, T_FLAG, T_DATA, T_END, T_DONE };

// Next half wave: sets tape.level, returns its length in cycles
static uint32_t tape_half(void) {
    if (tape.high) {
        tape.high = false;
        tape.level = 0;
        return tape.half2;
    }
    uint32_t h = 0, l = 0;
    for (;;) {
        switch (tape.phase) {
            case T_GAP:
                if (tape.pos + 2 > tape.size) { tape.phase = T_DONE; continue; }
                tape.blk_end = tape.data[tape.pos] | tape.data[tape.pos + 1] << 8;
                tape.blk = tape.pos + 2;
                tape.blk_end += tape.blk;
                if (tape.blk_end > tape.size) tape.blk_end = tape.size;
                tape.count = (tape.blk_end - tape.blk == 0x1A) ? 4096 : 512;
                tape.phase = T_PILOT;
                tape.level = 0;
                return S2C(22050);                          // 0.5 s silence
            case T_PILOT:
                if (tape.count-- > 0) { h = S2C(27); l = S2C(27); break; }
                tape.phase = T_SYNC;
                continue;
            case T_SYNC:
                h = S2C(8); l = S2C(11);
                tape.phase = T_FLAG;
                tape.byte = (tape.blk_end - tape.blk == 0x1A) ? 0x00 : 0xFF;
                tape.bit = 0;
                break;
            case T_FLAG:
            case T_DATA:
                if (tape.bit == 8) {
                    if (tape.blk >= tape.blk_end) { tape.phase = T_END; continue; }
                    tape.byte = tape.data[tape.blk++];
                    tape.bit = 0;
                    tape.phase = T_DATA;
                }
                if (tape.byte & (0x80 >> tape.bit)) { h = S2C(21); l = S2C(22); }
                else { h = S2C(10); l = S2C(11); }
                tape.bit++;
                break;
            case T_END:
                h = S2C(12); l = S2C(57);
                tape.pos = tape.blk_end;
                tape.phase = T_GAP;
                break;
            default:                                        // tape end: silence
                tape.level = 0;
                return 3250000u;
        }
        break;
    }
    tape.level = 1;
    tape.high = true;
    tape.half2 = l;
    return h;
}

static uint8_t tape_input(uint32_t abs_cycle) {
    if (!tape.loaded) return 0;
    if (!ace.cpu.iff1) tape.time += abs_cycle - tape.last_abs;   // runs during LOAD only
    tape.last_abs = abs_cycle;
    while (tape.time >= tape.seg_end) tape.seg_end += tape_half();
    return tape.level;
}

const char *jupace_insert_tape(const uint8_t *tap, size_t size) {
    if (size < 0x1C || tap[0] != 0x1A || tap[1] != 0x00) return "Nem Jupiter Ace .TAP fájl";
    if (!ready) {                               // the ROM was missing at the start
        const char *err = jupace_start(NULL, NULL);
        if (err) return err;
    }
    memset(&tape, 0, sizeof(tape));
    tape.data = tap;
    tape.size = size;
    tape.phase = T_GAP;
    tape.loaded = true;
    return NULL;
}

// -----------------------------------------------------------------------------

static uint8_t ace_in(z80_bus_t *bus, uint16_t port) {
    ace_t *a = (ace_t *)bus;
    if ((port & 0xFF) == 0x01) return 0;                      // joystick port: none
    if (port & 1) return 0xFF;
    uint8_t data = 0xFF;
    for (int i = 0; i < 8; i++) {
        if (!(port & (0x100 << i))) data &= a->keys[i];
    }
    if (tape_input(a->abs_base + (uint32_t)bus->in_cycles)) data &= ~0x20;
    beeper_set(&a->beeper, a->audio, a->frame_base + bus->in_cycles, ACE_CYCLES_PER_FRAME, 0);
    return data;
}

static void ace_out(z80_bus_t *bus, uint16_t port, uint8_t val, int cycles) {
    ace_t *a = (ace_t *)bus;
    (void)val;
    if (port & 1) return;
    beeper_set(&a->beeper, a->audio, a->frame_base + cycles, ACE_CYCLES_PER_FRAME, 1);
}

static const char *const rom_names[] = { "jupace.rom", "ace.rom", "jupiterace.rom", NULL };

const char *jupace_start(uint8_t *fb0, uint8_t *fb1) {
    ready = false;
    uint8_t *ram = emu_machine_ram();
    // another machine ran meanwhile: its tape may have replaced ours in PSRAM
    if (emu_machine_ram_owner() != EMU_OWNER_JUPACE) tape.loaded = false;
    emu_machine_ram_claim(EMU_OWNER_JUPACE);
    const char *err = sysrom_load(rom_names, ram + ACE_ROM_OFF, 0x2000);
    if (err) return err;

    memset(&ace, 0, sizeof(ace));
    memset(ram + ACE_VRAM_OFF, 0, 0x0C00);
    memset(ram + ACE_XRAM_OFF, 0, 0xC000);
    z80bus_map(&ace.bus, 0x0000, 0x2000, ram + ACE_ROM_OFF, NULL);
    for (int m = 0; m < 2; m++) {
        z80bus_map(&ace.bus, 0x2000 + m * 0x400, 0x400, ram + ACE_VRAM_OFF, ram + ACE_VRAM_OFF);
        z80bus_map(&ace.bus, 0x2800 + m * 0x400, 0x400, ram + ACE_CRAM_OFF, ram + ACE_CRAM_OFF);
    }
    for (int m = 0; m < 4; m++) {
        z80bus_map(&ace.bus, 0x3000 + m * 0x400, 0x400, ram + ACE_URAM_OFF, ram + ACE_URAM_OFF);
    }
    z80bus_map(&ace.bus, 0x4000, 0xC000, ram + ACE_XRAM_OFF, ram + ACE_XRAM_OFF);
    ace.bus.in = ace_in;
    ace.bus.out = ace_out;
    memset(ace.keys, 0xFF, sizeof(ace.keys));
    Z80Reset(&ace.cpu);
    if (fb0) memset(fb0, 0, 240 * 128);
    if (fb1) memset(fb1, 0, 240 * 128);
    lock_latched = true;
    ready = true;
    return NULL;
}

// TVC keyboard -> Ace half-rows (keys by label). Ace rows (bit 0..4):
//   0: SHIFT SYM Z X C   1: A S D F G   2: Q W E R T   3: 1 2 3 4 5
//   4: 0 9 8 7 6         5: P O I U Y   6: ENT L K J H 7: SPC M N B V
// TVC matrix as in spectrum.c (b7 ... b0):
//   0: 4 1 I 6 0 2 3 5     1: 7 O O * U 9 8 ^     2: R Q @ Z ; W E T
//   3: U P U [ O O I ]     4: F A < H \ S D G     5: J E U RET A L K DEL
//   6: V Y LOCK N SHIFT X C B                     7: M = SPC CTRL ESC . , ALT
static void update_keys(const uint8_t *m) {
    static const struct { uint8_t row, mask, ace_row, ace_bit; } keymap[] = {
        {0, 0x40, 3, 0}, {0, 0x04, 3, 1}, {0, 0x02, 3, 2}, {0, 0x80, 3, 3}, {0, 0x01, 3, 4}, // 1 2 3 4 5
        {0, 0x08, 4, 0}, {1, 0x04, 4, 1}, {1, 0x02, 4, 2}, {1, 0x80, 4, 3}, {0, 0x10, 4, 4}, // 0 9 8 7 6
        {2, 0x40, 2, 0}, {2, 0x04, 2, 1}, {2, 0x02, 2, 2}, {2, 0x80, 2, 3}, {2, 0x01, 2, 4}, // Q W E R T
        {4, 0x40, 1, 0}, {4, 0x04, 1, 1}, {4, 0x02, 1, 2}, {4, 0x80, 1, 3}, {4, 0x01, 1, 4}, // A S D F G
        {2, 0x10, 0, 2}, {6, 0x04, 0, 3}, {6, 0x02, 0, 4},                                   // Z X C
        {3, 0x40, 5, 0}, {3, 0x04, 5, 1}, {3, 0x02, 5, 2}, {3, 0x80, 5, 3}, {6, 0x40, 5, 4}, // P O I U Y
        {5, 0x10, 6, 0}, {5, 0x04, 6, 1}, {5, 0x02, 6, 2}, {5, 0x80, 6, 3}, {4, 0x10, 6, 4}, // ENT L K J H
        {7, 0x20, 7, 0}, {7, 0x80, 7, 1}, {6, 0x10, 7, 2}, {6, 0x01, 7, 3}, {6, 0x80, 7, 4}, // SPC M N B V
        {6, 0x08, 0, 0}, {7, 0x01, 0, 1},                                                    // SHIFT, ALT = SYM
    };
    uint8_t k[8];
    memset(k, 0xFF, sizeof(k));
#define PRESS(r, b) (k[r] &= (uint8_t)~(1u << (b)))
    for (size_t i = 0; i < sizeof(keymap) / sizeof(keymap[0]); i++) {
        if (m[keymap[i].row] & keymap[i].mask) PRESS(keymap[i].ace_row, keymap[i].ace_bit);
    }
    if (m[5] & 0x01) { PRESS(0, 0); PRESS(4, 0); }          // DEL = SHIFT + 0
    if (m[7] & 0x02) { PRESS(0, 1); PRESS(7, 2); }          // ',' = SYM + N
    if (m[7] & 0x04) { PRESS(0, 1); PRESS(7, 1); }          // '.' = SYM + M
    uint8_t j = m[8];
    if (j & 0x40) { PRESS(0, 0); PRESS(3, 4); }             // left  = SHIFT + 5
    if (j & 0x02) { PRESS(0, 0); PRESS(4, 4); }             // up    = SHIFT + 6
    if (j & 0x04) { PRESS(0, 0); PRESS(4, 3); }             // down  = SHIFT + 7
    if (j & 0x20) { PRESS(0, 0); PRESS(4, 2); }             // right = SHIFT + 8
    if ((j & 0x08) || (m[5] & 0x40)) PRESS(7, 0);           // FIRE / É = SPACE
#undef PRESS
    memcpy(ace.keys, k, sizeof(k));
}

static void render(uint8_t *fb) {
    const uint8_t *ram = emu_machine_ram();
    const uint8_t *vram = ram + ACE_VRAM_OFF;               // 0x2400 (= 0x2000)
    const uint8_t *cram = ram + ACE_CRAM_OFF;
    memset(fb, 0, 24 * 128);
    for (int row = 0; row < 24; row++) {
        for (int line = 0; line < 8; line++) {
            uint8_t *dst = fb + (24 + row * 8 + line) * 128;
            for (int col = 0; col < 32; col++) {
                uint8_t ch = vram[row * 32 + col];
                uint8_t g = cram[((ch & 0x7F) << 3) | line];
                if (ch & 0x80) g = (uint8_t)~g;
                for (int b = 0; b < 8; b += 2) {
                    *dst++ = (uint8_t)(((g & (0x80 >> b)) ? 0xF0 : 0) | ((g & (0x40 >> b)) ? 0x0F : 0));
                }
            }
        }
    }
    memset(fb + 216 * 128, 0, 24 * 128);
}

static void run_frame(uint32_t *audio) {
    ace.audio = audio;
    int done = 0;
    for (int line = 0; line < ACE_LINES; line++) {
        if (line == ACE_IRQ_LINE && ace.cpu.iff1) Z80Interrupt(&ace.cpu, 0xFF, &ace);
        ace.frame_base = done;
        int target = (line + 1) * ACE_CYCLES_PER_LINE;
        if (target > done) {
            int n = Z80Emulate(&ace.cpu, target - done, &ace);
            done += n;
            ace.abs_base += (uint32_t)n;
        }
    }
    beeper_end_frame(&ace.beeper, audio, ACE_CYCLES_PER_FRAME);
}

void jupace_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix) {
    if (tvc_matrix[6] & 0x20) {                             // LOCK: tape selector
        if (!lock_latched) {
            lock_latched = true;
            commander_open_mode(COMMANDER_MODE_JUPACE);
            return;
        }
    } else {
        lock_latched = false;
    }
    if (!ready) return;

    update_keys(tvc_matrix);
    // While the ROM loads from tape (interrupts off), run faster
    int frames = (tape.loaded && tape.phase != T_DONE && !ace.cpu.iff1) ? ACE_TURBO_FRAMES : 1;
    for (int f = 0; f < frames; f++) run_frame(f == frames - 1 ? audio_buf : NULL);
    if (fb) render(fb);
}
