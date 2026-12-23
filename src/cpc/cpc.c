// Amstrad CPC 6128 emulation (see cpc.h). Port decoding, Gate Array, CRTC,
// PPI and keyboard matrix after the CPCWiki hardware pages.

#include "cpc.h"
#include "fdc765.h"
#include "z80emu.h"
#include "z80bus.h"
#include "emu_mem.h"
#include "sysrom.h"
#include "ay8912.h"
#include "commander.h"
#include "spectrum_tape.h"   // the .CDT player (TZX format)

#include <string.h>

// 4 MHz, but every instruction is stretched to whole microseconds by the
// Gate Array: about 15 % fewer T-states per line than 256
#define CPC_CYCLES_PER_LINE  224
#define CPC_LINES            312
#define CPC_CYCLES_PER_FRAME (CPC_CYCLES_PER_LINE * CPC_LINES)
#define CPC_PSG_CLOCK        1000000
#define CPC_TOP_OFFSET       20     // CRTC line 0 -> overlay row (200 lines centred)

// System ROMs in PSRAM (EMU_PSRAM_SYSROM): OS, BASIC, AMSDOS
#define ROM_OS     0x0000
#define ROM_BASIC  0x4000
#define ROM_AMSDOS 0x8000

typedef struct {
    z80_bus_t bus;                  // must be first (z80emu context)
    Z80_STATE cpu;
    ay_t psg;
    uint16_t psg_buf[AY_SAMPLES_PER_FRAME];
    int frame_cycle_base;
    fdc_t fdc;

    // Gate Array
    uint8_t pen;
    uint8_t palette[17];            // hardware colour numbers (16 = border)
    uint8_t tvc_pen[17];
    uint8_t mode, mode_next;
    uint8_t rom_cfg;                // bit 2: lower ROM off, bit 3: upper ROM off
    uint8_t ram_cfg;
    uint8_t rom_sel;
    int int_counter;
    bool int_pending;
    int vsync_hsyncs;               // hsyncs since the vsync started (-1: none)

    // CRTC 6845
    uint8_t crtc_sel;
    uint8_t crtc[18];
    int vcc, vlc, adjust;           // character row, raster line, in adjust
    uint16_t ma_row;
    int vsync_left;
    int crtc_line;                  // lines since the CRTC frame start

    // Tape (.CDT): one CPC line (64 us) = 224 T-states of the TZX 3.5 MHz clock
    uint32_t tape_time;

    // PPI 8255
    uint8_t ppi_a, ppi_c, ppi_ctrl;
    uint8_t keys[10];               // keyboard lines, active low
} cpc_t;

static cpc_t cpc;
static const uint8_t *rom;          // PSRAM
static bool ready = false;
static bool lock_latched = true;
static bool roms_ok = false;

// Auto-typing (disk autostart)
static char autotype[32];
static int autotype_pos = -1, autotype_wait = 0;

// -----------------------------------------------------------------------------
// Colours: hardware colour number -> RGB (0 / 50 / 100 %) -> TVC colour
// -----------------------------------------------------------------------------
static const uint8_t hw_rgb[32][3] = {
    {1,1,1},{1,1,1},{0,2,1},{2,2,1},{0,0,1},{2,0,1},{0,1,1},{2,1,1},
    {2,0,1},{2,2,1},{2,2,0},{2,2,2},{2,0,0},{2,0,2},{2,1,0},{2,1,2},
    {0,0,1},{0,2,1},{0,2,0},{0,2,2},{0,0,0},{0,0,2},{0,1,0},{0,1,2},
    {1,0,1},{1,2,1},{1,2,0},{1,2,2},{1,0,0},{1,0,2},{1,1,0},{1,1,2},
};
static uint8_t hw_to_tvc[32];
static uint8_t m0_lut[256][2], m1_lut[256][4];

static void build_luts(void) {
    static const int lv[3] = { 0, 128, 255 };
    for (int c = 0; c < 32; c++) {
        int r = lv[hw_rgb[c][0]], g = lv[hw_rgb[c][1]], b = lv[hw_rgb[c][2]];
        int best = 0, best_d = 1 << 30;
        for (int t = 0; t < 16; t++) {
            int i = (t >> 3) & 1;
            int tr = (t & 4) ? (i ? 255 : 170) : (i ? 85 : 0);
            int tg = (t & 2) ? (i ? 255 : 170) : (i ? 85 : 0);
            int tb = (t & 1) ? (i ? 255 : 170) : (i ? 85 : 0);
            int d = 3 * (r - tr) * (r - tr) + 4 * (g - tg) * (g - tg) + 2 * (b - tb) * (b - tb);
            if (d < best_d) { best_d = d; best = t; }
        }
        hw_to_tvc[c] = (uint8_t)best;
    }
    for (int b = 0; b < 256; b++) {
        m0_lut[b][0] = (uint8_t)(((b >> 7) & 1) | (((b >> 3) & 1) << 1) | (((b >> 5) & 1) << 2) | (((b >> 1) & 1) << 3));
        m0_lut[b][1] = (uint8_t)(((b >> 6) & 1) | (((b >> 2) & 1) << 1) | (((b >> 4) & 1) << 2) | ((b & 1) << 3));
        for (int p = 0; p < 4; p++) {
            m1_lut[b][p] = (uint8_t)(((b >> (7 - p)) & 1) | (((b >> (3 - p)) & 1) << 1));
        }
    }
}

// -----------------------------------------------------------------------------
// Memory
// -----------------------------------------------------------------------------
static const uint8_t ram_banks[8][4] = {
    {0,1,2,3}, {0,1,2,7}, {4,5,6,7}, {0,3,2,7}, {0,4,2,3}, {0,5,2,3}, {0,6,2,3}, {0,7,2,3},
};

static void map_memory(void) {
    uint8_t *ram = emu_machine_ram();
    for (int s = 0; s < 4; s++) {
        uint8_t *p = ram + ram_banks[cpc.ram_cfg & 7][s] * 0x4000;
        z80bus_map(&cpc.bus, (uint32_t)s * 0x4000, 0x4000, p, p);
    }
    if (!(cpc.rom_cfg & 0x04)) {
        z80bus_map(&cpc.bus, 0x0000, 0x4000, rom + ROM_OS, ram + ram_banks[cpc.ram_cfg & 7][0] * 0x4000);
    }
    if (!(cpc.rom_cfg & 0x08)) {
        const uint8_t *u = rom + (cpc.rom_sel == 7 ? ROM_AMSDOS : ROM_BASIC);
        z80bus_map(&cpc.bus, 0xC000, 0x4000, u, ram + ram_banks[cpc.ram_cfg & 7][3] * 0x4000);
    }
}

// -----------------------------------------------------------------------------
// I/O
// -----------------------------------------------------------------------------
static void ga_write(uint8_t v) {
    switch (v >> 6) {
        case 0: cpc.pen = (v & 0x10) ? 16 : (v & 0x0F); break;
        case 1:
            cpc.palette[cpc.pen] = v & 0x1F;
            cpc.tvc_pen[cpc.pen] = hw_to_tvc[v & 0x1F];
            break;
        case 2:
            cpc.mode_next = v & 3;
            cpc.rom_cfg = v & 0x0C;
            if (v & 0x10) { cpc.int_counter = 0; cpc.int_pending = false; }
            map_memory();
            break;
        case 3:
            cpc.ram_cfg = v & 7;
            map_memory();
            break;
    }
}

static void psg_function(int cycles) {
    uint8_t f = cpc.ppi_c >> 6;
    if (f == 3) ay_select(&cpc.psg, cpc.ppi_a);
    else if (f == 2) ay_write(&cpc.psg, cpc.ppi_a, cpc.frame_cycle_base + cycles, cpc.psg_buf);
}

static uint8_t psg_read(void) {
    if (cpc.psg.sel == 14) {
        int line = cpc.ppi_c & 0x0F;
        return line < 10 ? cpc.keys[line] : 0xFF;
    }
    return ay_read(&cpc.psg);
}

static uint8_t cpc_in(z80_bus_t *bus, uint16_t port) {
    (void)bus;
    uint8_t v = 0xFF;
    if (!(port & 0x4000)) {                                 // CRTC
        int f = (port >> 8) & 3;
        if (f == 3 && cpc.crtc_sel >= 12 && cpc.crtc_sel <= 17) v = cpc.crtc[cpc.crtc_sel];
        else if (f == 3) v = 0;
    }
    if (!(port & 0x0800)) {                                 // PPI
        switch ((port >> 8) & 3) {
            case 0: v = ((cpc.ppi_c >> 6) == 1) ? psg_read() : cpc.ppi_a; break;
            case 1: {                                       // Amstrad, 50 Hz, VSYNC, tape in
                v = (uint8_t)(0x7E | (cpc.vsync_left > 0 ? 1 : 0));
                if ((cpc.ppi_c & 0x10) && zxtape_level_at(cpc.tape_time + (uint32_t)bus->in_cycles)) v |= 0x80;
                break;
            }
            case 2: v = cpc.ppi_c; break;
        }
    }
    if (!(port & 0x0480) && (port & 0x0100)) {              // FDC
        v = (port & 1) ? fdc_read_data(&cpc.fdc) : fdc_read_status(&cpc.fdc);
    }
    return v;
}

static void cpc_out(z80_bus_t *bus, uint16_t port, uint8_t val, int cycles) {
    (void)bus;
    if ((port & 0xC000) == 0x4000) ga_write(val);           // Gate Array (and RAM PAL)
    if (!(port & 0x4000)) {                                 // CRTC
        int f = (port >> 8) & 3;
        if (f == 0) cpc.crtc_sel = val & 0x1F;
        else if (f == 1 && cpc.crtc_sel < 18) cpc.crtc[cpc.crtc_sel] = val;
    }
    if (!(port & 0x2000)) {                                 // upper ROM select
        cpc.rom_sel = val;
        map_memory();
    }
    if (!(port & 0x0800)) {                                 // PPI
        switch ((port >> 8) & 3) {
            case 0: cpc.ppi_a = val; psg_function(cycles); break;
            case 2: cpc.ppi_c = val; psg_function(cycles); break;
            case 3:
                if (val & 0x80) {
                    cpc.ppi_ctrl = val;
                    cpc.ppi_c = 0;
                } else {
                    int bit = (val >> 1) & 7;
                    if (val & 1) cpc.ppi_c |= (uint8_t)(1 << bit);
                    else cpc.ppi_c &= (uint8_t)~(1 << bit);
                    psg_function(cycles);
                }
                break;
        }
    }
    if (!(port & 0x0480)) {                                 // FDC / motor
        if (port & 0x0100) {
            if (port & 1) fdc_write_data(&cpc.fdc, val);
        } else {
            cpc.fdc.motor = val & 1;
        }
    }
}

// -----------------------------------------------------------------------------
// Keyboard (TVC keys by label -> CPC matrix line / bit)
// -----------------------------------------------------------------------------
#define K(l, b) (uint8_t)((l) << 4 | (b))
static const struct { uint8_t row, mask, key; } keymap[] = {
    {0, 0x40, K(8,0)}, {0, 0x04, K(8,1)}, {0, 0x02, K(7,1)}, {0, 0x80, K(7,0)}, {0, 0x01, K(6,1)},  // 1-5
    {0, 0x10, K(6,0)}, {1, 0x80, K(5,1)}, {1, 0x02, K(5,0)}, {1, 0x04, K(4,1)}, {0, 0x08, K(4,0)},  // 6-0
    {2, 0x40, K(8,3)}, {2, 0x04, K(7,3)}, {2, 0x02, K(7,2)}, {2, 0x80, K(6,2)}, {2, 0x01, K(6,3)},  // Q W E R T
    {2, 0x10, K(8,7)}, {3, 0x80, K(5,2)}, {3, 0x02, K(4,3)}, {3, 0x04, K(4,2)}, {3, 0x40, K(3,3)},  // Z U I O P
    {4, 0x40, K(8,5)}, {4, 0x04, K(7,4)}, {4, 0x02, K(7,5)}, {4, 0x80, K(6,5)}, {4, 0x01, K(6,4)},  // A S D F G
    {4, 0x10, K(5,4)}, {5, 0x80, K(5,5)}, {5, 0x02, K(4,5)}, {5, 0x04, K(4,4)},                     // H J K L
    {6, 0x40, K(5,3)}, {6, 0x04, K(7,7)}, {6, 0x02, K(7,6)}, {6, 0x80, K(6,7)}, {6, 0x01, K(6,6)},  // Y X C V B
    {6, 0x10, K(5,6)}, {7, 0x80, K(4,6)},                                                           // N M
    {5, 0x10, K(2,2)}, {5, 0x01, K(9,7)}, {6, 0x08, K(2,5)}, {7, 0x10, K(2,7)}, {7, 0x08, K(8,2)},  // RET DEL SHIFT CTRL ESC
    {7, 0x20, K(5,7)}, {7, 0x02, K(4,7)}, {7, 0x04, K(3,7)}, {7, 0x01, K(1,1)},                     // SPACE , . ALT=COPY
    {7, 0x40, K(3,1)}, {2, 0x20, K(3,2)}, {2, 0x08, K(3,4)}, {1, 0x10, K(3,5)},                     // - @ ; *=:
    {3, 0x10, K(2,1)}, {3, 0x01, K(2,3)}, {4, 0x08, K(2,6)}, {1, 0x01, K(3,0)}, {4, 0x20, K(3,6)},  // [ ] \ ^ </
    {1, 0x08, K(8,4)}, {1, 0x40, K(8,6)}, {1, 0x20, K(2,0)},                                        // Ü=TAB Ö=CAPS Ó=CLR
};

static inline void press(uint8_t k) { cpc.keys[k >> 4] &= (uint8_t)~(1u << (k & 7)); }

// Characters for the auto-typing: key and shift
static uint8_t char_key(char c, bool *shift) {
    static const char *letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    static const uint8_t lkeys[26] = {
        K(8,5), K(6,6), K(7,6), K(7,5), K(7,2), K(6,5), K(6,4), K(5,4), K(4,3), K(5,5), K(4,5), K(4,4), K(4,6),
        K(5,6), K(4,2), K(3,3), K(8,3), K(6,2), K(7,4), K(6,3), K(5,2), K(6,7), K(7,3), K(7,7), K(5,3), K(8,7),
    };
    static const uint8_t dkeys[10] = { K(4,0), K(8,0), K(8,1), K(7,1), K(7,0), K(6,1), K(6,0), K(5,1), K(5,0), K(4,1) };
    *shift = false;
    const char *p = strchr(letters, c);
    if (c && p) return lkeys[p - letters];
    if (c >= '0' && c <= '9') return dkeys[c - '0'];
    switch (c) {
        case ' ': return K(5,7);
        case '\n': return K(2,2);
        case '"': *shift = true; return K(8,1);
        case '|': *shift = true; return K(3,2);
        case '.': return K(3,7);
        case ':': return K(3,5);
        case '-': return K(3,1);
        default: return 0xFF;
    }
}

static void update_keys(const uint8_t *m) {
    memset(cpc.keys, 0xFF, sizeof(cpc.keys));
    for (size_t i = 0; i < sizeof(keymap) / sizeof(keymap[0]); i++) {
        if (m[keymap[i].row] & keymap[i].mask) press(keymap[i].key);
    }
    uint8_t j = m[8];
    if (j & 0x02) { press(K(9,0)); press(K(0,0)); }         // up: joystick + cursor
    if (j & 0x04) { press(K(9,1)); press(K(0,2)); }         // down
    if (j & 0x40) { press(K(9,2)); press(K(1,0)); }         // left
    if (j & 0x20) { press(K(9,3)); press(K(0,1)); }         // right
    if ((j & 0x08) || (m[5] & 0x40)) press(K(9,5));         // fire 1: FIRE / É
    if ((j & 0x10) || (m[5] & 0x08)) press(K(9,4));         // fire 2: ACC / Á
    uint8_t j2 = m[9];                                      // external joystick -> joystick 2
    if (j2 & 0x02) press(K(6,0));
    if (j2 & 0x04) press(K(6,1));
    if (j2 & 0x40) press(K(6,2));
    if (j2 & 0x20) press(K(6,3));
    if (j2 & 0x08) press(K(6,5));
    if (j2 & 0x10) press(K(6,4));

    // auto-typing: each character held for 3 frames, then 3 frames released
    if (autotype_pos >= 0) {
        if (autotype_wait > 0) {
            autotype_wait--;
        } else {
            int step = autotype_pos;
            char c = autotype[step / 6];
            if (!c) {
                autotype_pos = -1;
            } else if (c == '~') {                          // pause ~1 s
                autotype_wait = 50;
                autotype_pos += 6;
            } else {
                if (step % 6 < 3) {
                    bool sh;
                    uint8_t k = char_key(c, &sh);
                    if (k != 0xFF) press(k);
                    if (sh) press(K(2,5));
                }
                autotype_pos++;
            }
        }
    }
}

// -----------------------------------------------------------------------------
// Video: one scanline per CPU line, CRTC counters as the 6845 (type 0)
// -----------------------------------------------------------------------------
static void render_line(uint8_t *fb) {
    // the last lines of the CRTC frame go to the top of the overlay
    int total = ((cpc.crtc[4] & 0x7F) + 1) * ((cpc.crtc[9] & 0x1F) + 1) + (cpc.crtc[5] & 0x1F);
    int y = cpc.crtc_line + CPC_TOP_OFFSET;
    if (y >= total) y -= total;
    if (!fb || y < 0 || y >= 240) return;
    uint8_t *dst = fb + y * 128;
    uint8_t border = cpc.tvc_pen[16];
    int r1 = cpc.crtc[1];
    bool display = cpc.vcc < cpc.crtc[6] && !cpc.adjust && r1 > 0;
    if (!display) {
        memset(dst, (uint8_t)(border << 4 | border), 128);
        return;
    }
    const uint8_t *ram = emu_machine_ram();   // the screen is always in the base 64 kB
    int width = r1 * 16;                      // in mode 2 pixels
    int centre = width / 2;
    uint8_t px[2];
    for (int x = 0; x < 256; x++) {
        int hx = ((x - 128) * 5) / 2 + centre;
        uint8_t c;
        if (hx < 0 || hx >= width) {
            c = border;
        } else {
            uint16_t m = (uint16_t)(cpc.ma_row + (hx >> 4));
            uint16_t addr = (uint16_t)(((m & 0x3000) << 2) | ((cpc.vlc & 7) << 11) | ((m & 0x3FF) << 1) | ((hx >> 3) & 1));
            uint8_t b = ram[addr];
            uint8_t pen;
            switch (cpc.mode) {
                case 0: pen = m0_lut[b][(hx >> 2) & 1]; break;
                case 1: pen = m1_lut[b][(hx >> 1) & 3]; break;
                case 2: pen = (b >> (7 - (hx & 7))) & 1; break;
                default: pen = m0_lut[b][(hx >> 2) & 1] & 3; break;
            }
            c = cpc.tvc_pen[pen];
        }
        px[x & 1] = c;
        if (x & 1) dst[x >> 1] = (uint8_t)(px[0] << 4 | px[1]);
    }
}

static void crtc_new_frame(void) {
    cpc.vcc = 0;
    cpc.vlc = 0;
    cpc.adjust = 0;
    cpc.crtc_line = 0;
    cpc.ma_row = (uint16_t)(((cpc.crtc[12] & 0x3F) << 8) | cpc.crtc[13]);
}

static bool tape_running(void) {
    return (cpc.ppi_c & 0x10) && zxtape_loaded() && !zxtape_finished();   // motor on
}

static void end_of_line(void) {
    if (tape_running()) cpc.tape_time += CPC_CYCLES_PER_LINE;
    // Gate Array interrupt counter: one step per HSYNC, interrupt every 52;
    // two HSYNCs after the VSYNC starts it is synchronised to the frame
    if (++cpc.int_counter >= 52) {
        cpc.int_counter = 0;
        cpc.int_pending = true;
    }
    if (cpc.vsync_hsyncs >= 0 && ++cpc.vsync_hsyncs == 2) {
        if (cpc.int_counter >= 32) cpc.int_pending = true;
        cpc.int_counter = 0;
        cpc.vsync_hsyncs = -1;
    }
    if (cpc.vsync_left > 0) cpc.vsync_left--;

    // CRTC vertical counters
    cpc.crtc_line++;
    if (cpc.adjust) {
        if (++cpc.adjust > cpc.crtc[5]) crtc_new_frame();
    } else if (cpc.vlc >= (cpc.crtc[9] & 0x1F)) {
        cpc.vlc = 0;
        if (cpc.vcc >= (cpc.crtc[4] & 0x7F)) {
            if (cpc.crtc[5] & 0x1F) cpc.adjust = 1;
            else crtc_new_frame();
        } else {
            cpc.vcc++;
            cpc.ma_row = (uint16_t)(cpc.ma_row + cpc.crtc[1]);
        }
    } else {
        cpc.vlc++;
    }
    if (cpc.crtc_line > 400) crtc_new_frame();          // safety: nonsense register values
    if (!cpc.adjust && cpc.vlc == 0 && cpc.vcc == (cpc.crtc[7] & 0x7F) && cpc.vsync_left == 0) {
        int len = cpc.crtc[3] >> 4;
        cpc.vsync_left = len ? len : 16;
        cpc.vsync_hsyncs = 0;
    }
    cpc.mode = cpc.mode_next;                           // mode changes at HSYNC
}

// -----------------------------------------------------------------------------

static const char *const os_names[] = { "cpc6128.rom", "cpc6128os.rom", NULL };
static const char *const amsdos_names[] = { "amsdos.rom", "cpcados.rom", NULL };

static void reset_machine(void) {
    uint8_t *ram = emu_machine_ram();
    zxtape_eject();                                      // the tape time starts again
    fdc_t fdc = cpc.fdc;                                 // the disk stays in the drive
    memset(&cpc, 0, sizeof(cpc));
    cpc.fdc = fdc;
    memset(ram, 0, EMU_MACHINE_RAM_SIZE);
    ay_init(&cpc.psg, CPC_PSG_CLOCK, CPC_CYCLES_PER_FRAME);
    static const uint8_t crtc_init[18] = { 63, 40, 46, 0x8E, 38, 0, 25, 30, 0, 7, 0, 0, 0x30, 0, 0, 0, 0, 0 };
    memcpy(cpc.crtc, crtc_init, sizeof(crtc_init));
    for (int i = 0; i < 17; i++) { cpc.palette[i] = 0x14; cpc.tvc_pen[i] = hw_to_tvc[0x14]; }
    cpc.vsync_hsyncs = -1;
    memset(cpc.keys, 0xFF, sizeof(cpc.keys));
    cpc.bus.in = cpc_in;
    cpc.bus.out = cpc_out;
    map_memory();
    crtc_new_frame();
    Z80Reset(&cpc.cpu);
}

const char *cpc_start(uint8_t *fb0, uint8_t *fb1) {
    ready = false;
    static bool luts = false;
    if (!luts) { build_luts(); luts = true; }
    if (!emu_psram_ok()) return "Nincs PSRAM a kártyán";
    rom = emu_psram(EMU_PSRAM_SYSROM);
    const char *err = sysrom_load(os_names, (uint8_t *)rom + ROM_OS, 0x8000);   // OS + BASIC
    if (err) return err;
    err = sysrom_load(amsdos_names, (uint8_t *)rom + ROM_AMSDOS, 0x4000);
    if (err) return err;
    roms_ok = true;
    if (emu_machine_ram_owner() != EMU_OWNER_CPC) cpc.fdc.image = NULL;
    emu_machine_ram_claim(EMU_OWNER_CPC);
    reset_machine();
    autotype_pos = -1;
    if (fb0) memset(fb0, 0, 240 * 128);
    if (fb1) memset(fb1, 0, 240 * 128);
    lock_latched = true;
    ready = true;
    return NULL;
}

// Disk autostart: RUN"name of the first BASIC / binary program in the
// directory (DATA format: track 0, sectors C1-C4; SYSTEM: track 2, 41-44)
static void plan_autostart(void) {
    char name[9] = "";
    for (int fmt = 0; fmt < 2 && !name[0]; fmt++) {
        int track = fmt ? 2 : 0;
        uint8_t first = fmt ? 0x41 : 0xC1;
        for (int s = 0; s < 4 && !name[0]; s++) {
            int len;
            const uint8_t *d = fdc_find_sector(&cpc.fdc, track, 0, (uint8_t)(first + s), &len);
            if (!d) break;
            for (int e = 0; e + 32 <= len && !name[0]; e += 32) {
                const uint8_t *de = d + e;
                if (de[0] != 0 || de[12] != 0) continue;         // user 0, first extent
                char ext[4];
                for (int i = 0; i < 3; i++) ext[i] = (char)(de[9 + i] & 0x7F);
                ext[3] = 0;
                if (strcmp(ext, "BAS") && strcmp(ext, "BIN") && strcmp(ext, "   ")) continue;
                int n = 0;
                for (int i = 0; i < 8; i++) {
                    char c = (char)(de[1 + i] & 0x7F);
                    if (c != ' ') name[n++] = c;
                }
                name[n] = 0;
            }
        }
    }
    if (name[0]) {
        strcpy(autotype, "RUN\"");
        strcat(autotype, name);
        strcat(autotype, "\n");
    } else {
        strcpy(autotype, "CAT\n");
    }
    autotype_pos = 0;
    autotype_wait = 150;                                    // ~3 s: the CPC boots
}

const char *cpc_insert_disk(uint8_t *dsk, size_t size) {
    zxtape_eject();                             // same PSRAM area as the tape image
    const char *err = fdc_insert(&cpc.fdc, dsk, size);
    if (err) return err;
    if (!roms_ok) {
        fdc_t f = cpc.fdc;
        err = cpc_start(NULL, NULL);
        cpc.fdc = f;
        if (err) return err;
    } else {
        emu_machine_ram_claim(EMU_OWNER_CPC);
        reset_machine();
        ready = true;
    }
    plan_autostart();
    return NULL;
}

const char *cpc_insert_tape(const uint8_t *cdt, size_t size) {
    if (size < 10 || memcmp(cdt, "ZXTape!\x1A", 8) != 0) return "Nem .CDT fájl";
    const char *err;
    if (!roms_ok || emu_machine_ram_owner() != EMU_OWNER_CPC) {
        err = cpc_start(NULL, NULL);
        if (err) return err;
    } else {
        reset_machine();
        ready = true;
    }
    cpc.fdc.image = NULL;                       // same PSRAM area as the disk image
    err = zxtape_insert(cdt, size, true);
    if (err) return err;
    // the CPC waits ~2 s for the motor before it listens: a tape that starts
    // with its pilot tone at once would be missed
    zxtape_lead_in(3 * 3500000u);
    // the 6128 loads from disc by default: |TAPE, RUN", then a key for
    // "Press PLAY then any key"
    strcpy(autotype, "|TAPE\nRUN\"\n~ ");
    autotype_pos = 0;
    autotype_wait = 150;
    return NULL;
}

const char *cpc_load_sna(const uint8_t *s, size_t size) {
    if (size < 0x100 + 0x10000 || memcmp(s, "MV - SNA", 8) != 0) return "Nem CPC .SNA fájl";
    if (!roms_ok || emu_machine_ram_owner() != EMU_OWNER_CPC) {
        const char *err = cpc_start(NULL, NULL);
        if (err) return err;
    } else {
        reset_machine();
    }
    Z80_STATE *z = &cpc.cpu;
    z->registers.word[Z80_AF] = (uint16_t)(s[0x12] << 8 | s[0x11]);
    z->registers.word[Z80_BC] = (uint16_t)(s[0x14] << 8 | s[0x13]);
    z->registers.word[Z80_DE] = (uint16_t)(s[0x16] << 8 | s[0x15]);
    z->registers.word[Z80_HL] = (uint16_t)(s[0x18] << 8 | s[0x17]);
    z->r = s[0x19];
    z->i = s[0x1A];
    z->iff1 = s[0x1B] & 1;
    z->iff2 = s[0x1C] & 1;
    z->registers.word[Z80_IX] = (uint16_t)(s[0x1E] << 8 | s[0x1D]);
    z->registers.word[Z80_IY] = (uint16_t)(s[0x20] << 8 | s[0x1F]);
    z->registers.word[Z80_SP] = (uint16_t)(s[0x22] << 8 | s[0x21]);
    z->pc = s[0x24] << 8 | s[0x23];
    z->im = s[0x25] & 3;
    z->alternates[Z80_AF] = (uint16_t)(s[0x27] << 8 | s[0x26]);
    z->alternates[Z80_BC] = (uint16_t)(s[0x29] << 8 | s[0x28]);
    z->alternates[Z80_DE] = (uint16_t)(s[0x2B] << 8 | s[0x2A]);
    z->alternates[Z80_HL] = (uint16_t)(s[0x2D] << 8 | s[0x2C]);
    for (int i = 0; i < 17; i++) {
        cpc.palette[i] = s[0x2F + i] & 0x1F;
        cpc.tvc_pen[i] = hw_to_tvc[cpc.palette[i]];
    }
    cpc.pen = (s[0x2E] & 0x10) ? 16 : (s[0x2E] & 0x0F);
    cpc.mode = cpc.mode_next = s[0x40] & 3;
    cpc.rom_cfg = s[0x40] & 0x0C;
    cpc.ram_cfg = s[0x41] & 7;
    cpc.crtc_sel = s[0x42];
    memcpy(cpc.crtc, s + 0x43, 18);
    cpc.rom_sel = s[0x55];
    cpc.ppi_a = s[0x56];
    cpc.ppi_c = s[0x58];
    cpc.ppi_ctrl = s[0x59];
    cpc.psg.sel = s[0x5A] & 0x0F;
    for (int r = 0; r < 16; r++) ay_set_reg(&cpc.psg, (uint8_t)r, s[0x5B + r]);
    size_t kb = (size_t)(s[0x6B] | s[0x6C] << 8);
    if (kb != 64 && kb != 128) kb = 64;
    if (size < 0x100 + kb * 1024) kb = 64;
    memcpy(emu_machine_ram(), s + 0x100, kb * 1024);
    map_memory();
    crtc_new_frame();
    autotype_pos = -1;
    ready = true;
    return NULL;
}

static void run_frame(uint8_t *fb);

void cpc_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix) {
    if (tvc_matrix[6] & 0x20) {                             // LOCK: Commander
        if (!lock_latched) {
            lock_latched = true;
            commander_open_mode(COMMANDER_MODE_CPC);
            return;
        }
    } else {
        lock_latched = false;
    }
    if (!ready) return;

    update_keys(tvc_matrix);
    // while the tape motor runs: 8 frames per TVC frame (only the last shown)
    int frames = tape_running() ? 8 : 1;
    for (int f = 0; f < frames; f++) {
        bool last = f == frames - 1;
        run_frame(last ? fb : NULL);
        ay_end_frame(&cpc.psg, cpc.psg_buf);
    }
    if (audio_buf) {
        for (int i = 0; i < AY_SAMPLES_PER_FRAME; i++) {
            uint32_t v = 16384u + 2u * cpc.psg_buf[i];       // 16-bit DAC
            audio_buf[i] = ((v >> 8) << 16) | (v & 0xFF);
        }
    }
}

static void run_frame(uint8_t *fb) {
    int done = 0;
    for (int line = 0; line < CPC_LINES; line++) {
        if (cpc.int_pending && cpc.cpu.iff1) {
            Z80Interrupt(&cpc.cpu, 0xFF, &cpc);
            cpc.int_pending = false;
            cpc.int_counter &= 0x1F;                        // acknowledge
        }
        render_line(fb);
        cpc.frame_cycle_base = done;
        int target = (line + 1) * CPC_CYCLES_PER_LINE;
        if (target > done) done += Z80Emulate(&cpc.cpu, target - done, &cpc);
        end_of_line();
    }
}
