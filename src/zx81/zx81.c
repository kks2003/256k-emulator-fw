// Sinclair ZX81 emulation (see zx81.h)

#include "zx81.h"
#include "z80emu.h"
#include "z80bus.h"
#include "emu_mem.h"
#include "sysrom.h"
#include "ay8912.h"
#include "commander.h"

#include <stdbool.h>
#include <string.h>

#define LINE_CYCLES   207
#define FRAME_CYCLES  65000                     // of a TVC frame at 3.25 MHz
#define FIRST_CHAR    71                        // cycles from the line interrupt to the first character
#define FIRST_LINE    33                        // the line shown at the top (the text begins 24 lower)
#define PAPER         0xFF                      // two pixels, bright white
#define FB_STRIDE     128
#define SILENCE       (128u << 16)

// Machine RAM layout (emu_mem.h)
#define ROM_OFF       0x00000                   // 8 kB
#define UDG_OFF       0x02000                   // 8 kB at 0x2000
#define RAM_OFF       0x04000                   // 32 kB at 0x4000
#define STATE_OFF     0x10000

typedef struct {
    z80_bus_t bus;                              // must be first (z80emu context)
    Z80_STATE cpu;
    bool halted, nmi_on, vsync, frame_done;
    int hc;                                     // cycles since the last line sync
    int line, row;                              // since the vertical sync; row: 0..7 of a character
    int t;                                      // cycles of this frame
    uint8_t *fb;
    uint8_t keys[8];                            // half-rows, active low (A8..A15)
    int typing;                                 // frames since the reset while LOAD "" is typed, 0: not
    bool sound;
    ay_t ay;
    uint16_t ay_buf[AY_SAMPLES_PER_FRAME];
} zx81_t;

#define zx (*(zx81_t *)(void *)(emu_machine_ram_mem + STATE_OFF))
_Static_assert(STATE_OFF + sizeof(zx81_t) <= EMU_MACHINE_RAM_SIZE, "ZX81 state must fit the machine RAM");

static bool ready = false, lock_latched = true;
static const uint8_t *prog = NULL;              // the program file in PSRAM
static uint16_t prog_size = 0;

// --- ULA --------------------------------------------------------------------------
static void vsync_ends(void) {
    if (!zx.vsync) return;
    zx.vsync = false;
    if (zx.line > 180) zx.frame_done = true;
    zx.line = zx.row = 0;
}

static uint8_t port_in(z80_bus_t *bus, uint16_t port) {
    (void)bus;
    if (port & 1) return 0xFF;
    if (!zx.nmi_on) zx.vsync = true;
    uint8_t v = 0x1F;
    for (int i = 0; i < 8; i++) if (!(port & (0x100 << i))) v &= zx.keys[i];
    return v | 0x60;                            // 50 Hz machine, no tape signal
}

static void port_out(z80_bus_t *bus, uint16_t port, uint8_t val, int cycles) {
    (void)bus;
    if (!(port & 1)) zx.nmi_on = true;
    else if (!(port & 2)) zx.nmi_on = false;
    vsync_ends();
    uint8_t p = (uint8_t)port;
    if (p == 0xDF || p == 0xCF) {
        ay_select(&zx.ay, val);
    } else if (p == 0x0F || p == 0x1F) {
        int c = zx.t + cycles;
        ay_write(&zx.ay, val, c < FRAME_CYCLES ? c : FRAME_CYCLES - 1, zx.ay_buf);
        zx.sound = true;
    }
}

static void new_line(void) {
    if (zx.vsync) return;                       // the counter is held
    zx.line++;
    zx.row = (zx.row + 1) & 7;
}

static void draw_char(uint8_t op) {
    int x = zx.hc - FIRST_CHAR, y = zx.line - FIRST_LINE;       // x: pairs of pixels
    if (!zx.fb || y < 0 || y >= 240 || x <= -4 || x >= FB_STRIDE) return;
    uint16_t a;
    if (zx.cpu.i >= 0x40) a = (uint16_t)(zx.cpu.i << 8 | zx.cpu.r);     // "WRX" graphics: from the refresh address
    else a = (uint16_t)((zx.cpu.i & 0xFE) << 8 | (op & 0x3F) << 3 | zx.row);
    uint8_t g = z80bus_read(&zx.bus, a);
    if (op & 0x80) g = (uint8_t)~g;
    uint8_t *d = zx.fb + y * FB_STRIDE + x;
    for (int i = 0; i < 4; i++, g = (uint8_t)(g << 2)) {
        if ((unsigned)(x + i) < FB_STRIDE) d[i] = (uint8_t)((g & 0x80 ? 0 : PAPER & 0xF0) | (g & 0x40 ? 0 : PAPER & 0x0F));
    }
}

// --- processor -----------------------------------------------------------------------
static void refresh(void) { zx.cpu.r = (zx.cpu.r & 0x80) | ((zx.cpu.r + 1) & 0x7F); }

static void serve_tape(void) {                  // the ROM would read the tape now
    uint32_t n = prog_size;
    if (n > 0x7FF7) n = 0x7FF7;
    memcpy(emu_machine_ram_mem + RAM_OFF + 9, prog, n);
    zx.cpu.pc = 0x0207;                         // the way out of the loader
}

static void step(void) {
    const uint16_t pc = zx.cpu.pc;
    int n = 4;
    bool display = pc >= 0x8000;
    const bool irq = !(zx.cpu.r & 0x40);        // the line interrupt is bit 6 of the refresh address
    const uint8_t op = z80bus_read(&zx.bus, pc);
    if (zx.halted) {
        refresh();
        display = true;
    } else if (op == 0x76) {
        zx.halted = display = true;
        zx.cpu.pc++;
        refresh();
    } else if (display && !(op & 0x40)) {       // a character of the screen, a NOP for the processor
        draw_char(op);
        zx.cpu.pc++;
        refresh();
    } else {
        if (pc == 0x0347 && prog) serve_tape();
        n = Z80Emulate(&zx.cpu, 1, &zx);
    }
    zx.hc += n;
    zx.t += n;
    bool line = zx.hc >= LINE_CYCLES;
    if (line) {
        zx.hc -= LINE_CYCLES;
        new_line();
    }
    if (display && irq && zx.cpu.iff1) {        // it also starts the line
        if (zx.hc > LINE_CYCLES / 2) new_line();
        zx.halted = false;
        zx.hc = Z80Interrupt(&zx.cpu, 0xFF, &zx);
        zx.t += zx.hc;
    } else if (line && zx.nmi_on) {
        zx.halted = false;
        n = Z80NonMaskableInterrupt(&zx.cpu, &zx);
        zx.hc += n;
        zx.t += n;
    }
}

// --- start ----------------------------------------------------------------------------
const char *zx81_start(uint8_t *fb0, uint8_t *fb1) {
    static const char *const names[] = { "zx81.rom", "open81.rom", "zx81_v2.rom", NULL };
    ready = false;
    if (emu_machine_ram_owner() != EMU_OWNER_ZX81) prog = NULL;     // another machine used the file area
    emu_machine_ram_claim(EMU_OWNER_ZX81);
    uint8_t *ram = emu_machine_ram_mem;
    const char *err = sysrom_load(names, ram + ROM_OFF, 0x2000);
    if (err) return err;
    memset(ram + UDG_OFF, 0, 0x2000 + 0x8000);
    memset(&zx, 0, sizeof(zx));
    z80bus_map(&zx.bus, 0x0000, 0x2000, ram + ROM_OFF, NULL);
    z80bus_map(&zx.bus, 0x2000, 0x2000, ram + UDG_OFF, ram + UDG_OFF);
    z80bus_map(&zx.bus, 0x4000, 0x8000, ram + RAM_OFF, ram + RAM_OFF);
    z80bus_map(&zx.bus, 0xC000, 0x4000, ram + RAM_OFF, ram + RAM_OFF);
    zx.bus.in = port_in;
    zx.bus.out = port_out;
    memset(zx.keys, 0xFF, sizeof(zx.keys));
    ay_init(&zx.ay, 1625000, FRAME_CYCLES);
    ay_reset(&zx.ay);
    Z80Reset(&zx.cpu);
    zx.typing = prog ? 1 : 0;
    if (fb0) memset(fb0, 0, 240 * FB_STRIDE);
    if (fb1) memset(fb1, 0, 240 * FB_STRIDE);
    lock_latched = true;
    ready = true;
    return NULL;
}

const char *zx81_load(const uint8_t *file, size_t size, const char *name) {
    size_t len = strlen(name);
    if (len > 4 && name[len - 4] == '.' && (name[len - 3] == 'p' || name[len - 3] == 'P')) {    // .P81: the name of the program is in front
        size_t i = 0;
        while (i < size && i < 128 && !(file[i] & 0x80)) i++;
        i++;
        if (i >= size) return "Hibás .P81 fájl";
        file += i;
        size -= i;
    }
    // system variables from 0x4009 on: the end of the program (E_LINE) tells the length
    if (size < 0x74) return "Hibás .P fájl";
    size_t end = (size_t)(file[0x4014 - 0x4009] | file[0x4015 - 0x4009] << 8);
    if (end < 0x407D || end > 0xC000) return "Nem ZX81 program";
    if (size > 0x7FF7) return "Túl nagy program";
    emu_machine_ram_claim(EMU_OWNER_ZX81);
    prog = file;
    prog_size = (uint16_t)size;
    return zx81_start(NULL, NULL);
}

// --- keyboard ----------------------------------------------------------------------------
// Half-rows (bit 0..4): 0: SHIFT Z X C V  1: A S D F G  2: Q W E R T  3: 1 2 3 4 5
//   4: 0 9 8 7 6  5: P O I U Y  6: NEWLINE L K J H  7: SPACE . M N B
static void update_keys(const uint8_t *m) {
    static const struct { uint8_t row, mask, key; } map[] = {   // key: half-row * 8 + bit
        {0, 0x40, 030}, {0, 0x04, 031}, {0, 0x02, 032}, {0, 0x80, 033}, {0, 0x01, 034}, // 1 2 3 4 5
        {0, 0x08, 040}, {1, 0x04, 041}, {1, 0x02, 042}, {1, 0x80, 043}, {0, 0x10, 044}, // 0 9 8 7 6
        {2, 0x40, 020}, {2, 0x04, 021}, {2, 0x02, 022}, {2, 0x80, 023}, {2, 0x01, 024}, // Q W E R T
        {4, 0x40, 010}, {4, 0x04, 011}, {4, 0x02, 012}, {4, 0x80, 013}, {4, 0x01, 014}, // A S D F G
        {2, 0x10, 001}, {6, 0x04, 002}, {6, 0x02, 003}, {6, 0x80, 004},                 // Z X C V
        {3, 0x40, 050}, {3, 0x04, 051}, {3, 0x02, 052}, {3, 0x80, 053}, {6, 0x40, 054}, // P O I U Y
        {5, 0x10, 060}, {5, 0x04, 061}, {5, 0x02, 062}, {5, 0x80, 063}, {4, 0x10, 064}, // RETURN L K J H
        {7, 0x20, 070}, {7, 0x04, 071}, {7, 0x80, 072}, {6, 0x10, 073}, {6, 0x01, 074}, // SPACE . M N B
        {6, 0x08, 000},                                                                 // SHIFT
        {8, 0x40, 034}, {8, 0x04, 044}, {8, 0x02, 043}, {8, 0x20, 042}, {8, 0x08, 040}, // joystick: 5 6 7 8 0
        {9, 0x40, 034}, {9, 0x04, 044}, {9, 0x02, 043}, {9, 0x20, 042}, {9, 0x08, 040},
        {5, 0x40, 040},                                                                 // É = 0
        {5, 0x01, 000}, {5, 0x01, 040},                                                 // DEL = SHIFT + 0
        {5, 0x08, 000}, {5, 0x08, 041},                                                 // Á = SHIFT + 9: GRAPHICS
        {5, 0x20, 000}, {5, 0x20, 060},                                                 // Ű = SHIFT + NEW LINE: FUNCTION
        {7, 0x02, 000}, {7, 0x02, 071},                                                 // ',' = SHIFT + .
    };
    memset(zx.keys, 0xFF, sizeof(zx.keys));
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (m[map[i].row] & map[i].mask) zx.keys[map[i].key >> 3] &= (uint8_t)~(1u << (map[i].key & 7));
    }
}

#define TYPE_FROM 125                           // pictures after the RAM test: the screen is being built
#define TYPE_KEY  12

static void type_load(void) {                   // J = LOAD, SHIFT + P = quote
    memset(zx.keys, 0xFF, sizeof(zx.keys));
    if (!zx.frame_done) return;                 // no picture yet: the RAM test is running
    int n = zx.typing++ - TYPE_FROM;
    if (n < 0) return;
    int key = n / TYPE_KEY;
    if (key > 3) { zx.typing = 0; return; }
    if (n % TYPE_KEY >= TYPE_KEY / 2) return;
    if (key == 0) zx.keys[6] = (uint8_t)~0x08;
    else if (key == 3) zx.keys[6] = (uint8_t)~0x01;
    else { zx.keys[0] = (uint8_t)~0x01; zx.keys[5] = (uint8_t)~0x01; }
}

// --- frame ---------------------------------------------------------------------------------
static void run_frame(uint8_t *fb) {
    zx.fb = fb;
    zx.t = 0;
    zx.frame_done = false;
    if (fb) memset(fb, PAPER, 240 * FB_STRIDE);
    while (!zx.frame_done && zx.t < FRAME_CYCLES + 2 * LINE_CYCLES) step();
}

void zx81_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *m) {
    bool stop = !ready;
    if (m[6] & 0x20) {                          // LOCK: program selector
        if (!lock_latched) {
            lock_latched = true;
            commander_open_mode(COMMANDER_MODE_ZX81);
            stop = true;
        }
    } else {
        lock_latched = false;
    }
    if (stop) {
        if (audio_buf) for (int i = 0; i < AY_SAMPLES_PER_FRAME; i++) audio_buf[i] = SILENCE;
        if (fb) memset(fb, 0, 240 * FB_STRIDE);
        return;
    }

    for (int i = 0; zx.typing && i < 5; i++) {  // the start and LOAD "" faster
        type_load();
        run_frame(NULL);
    }
    if (!zx.typing) update_keys(m);
    run_frame(fb);

    if (zx.sound) ay_end_frame(&zx.ay, zx.ay_buf);
    if (audio_buf) {
        for (int i = 0; i < AY_SAMPLES_PER_FRAME; i++) {
            uint32_t v = 32768u + (zx.sound ? zx.ay_buf[i] : 0);
            audio_buf[i] = (v >> 8) << 16 | (v & 0xFF);
        }
    }
}
