// ColecoVision emulation. Memory/I/O map and controller encoding after MAME:
// src/mame/coleco/coleco.cpp, coleco_m.cpp (BSD-3-Clause).

#include "coleco.h"
#include "z80emu.h"
#include "z80bus.h"
#include "emu_mem.h"
#include "sysrom.h"
#include "tms9918.h"
#include "sn76489.h"
#include "commander.h"

#include <string.h>

#define CV_CLOCK            3546893                 // PAL
#define CV_CYCLES_PER_LINE  228
#define CV_LINES            313
#define CV_CYCLES_PER_FRAME (CV_CYCLES_PER_LINE * CV_LINES)

// Machine RAM layout (emu_mem.h)
#define CV_CART_OFF  0x00000    // cartridge, up to 32 kB (0x8000-0xFFFF)
#define CV_CART_MAX  0x8000
#define CV_BIOS_OFF  0x08000    // 8 kB BIOS (0x0000-0x1FFF)
#define CV_RAM_OFF   0x0A000    // 1 kB RAM (0x6000-0x7FFF, mirrored)
#define CV_VRAM_OFF  0x10000    // 16 kB video RAM

typedef struct {
    z80_bus_t bus;              // must be first (z80emu context)
    Z80_STATE cpu;
    tms9918_t vdp;
    sn76489_t psg;
    int16_t psg_buf[SN_SAMPLES_PER_FRAME];
    int frame_cycle_base;
    bool joy_mode;              // false: keypad, true: joystick
    uint8_t joy[2], keypad[2];  // read values in both modes
    bool nmi_line;
} cv_t;

static cv_t cv;
static bool cart_loaded = false;
static bool ready = false;
static bool lock_latched = true;

static uint8_t cv_in(z80_bus_t *bus, uint16_t port) {
    cv_t *c = (cv_t *)bus;
    switch (port & 0xE0) {
        case 0xA0: return (port & 1) ? tms9918_read_status(&c->vdp) : tms9918_read_data(&c->vdp);
        case 0xE0: {
            int p = (port & 0x02) ? 1 : 0;
            return c->joy_mode ? c->joy[p] : c->keypad[p];
        }
        default: return 0xFF;
    }
}

static void cv_out(z80_bus_t *bus, uint16_t port, uint8_t val, int cycles) {
    cv_t *c = (cv_t *)bus;
    switch (port & 0xE0) {
        case 0x80: c->joy_mode = false; break;
        case 0xC0: c->joy_mode = true; break;
        case 0xA0: if (port & 1) tms9918_write_ctrl(&c->vdp, val); else tms9918_write_data(&c->vdp, val); break;
        case 0xE0: sn76489_write(&c->psg, val, c->frame_cycle_base + cycles, c->psg_buf); break;
        default: break;
    }
}

static const char *const cv_bios_names[] = { "coleco.rom", "colecovision.rom", "coleco.bin", NULL };

const char *coleco_load_cart(const uint8_t *rom, size_t size) {
    if (size == 0 || size > CV_CART_MAX) return "Túl nagy cartridge (max 32k)";
    uint8_t *ram = emu_machine_ram();
    emu_machine_ram_claim(EMU_OWNER_COLECO);
    memset(ram + CV_CART_OFF, 0xFF, CV_CART_MAX);
    memcpy(ram + CV_CART_OFF, rom, size);
    cart_loaded = true;
    return coleco_start(NULL, NULL);
}

const char *coleco_start(uint8_t *fb0, uint8_t *fb1) {
    ready = false;
    if (!cart_loaded || emu_machine_ram_owner() != EMU_OWNER_COLECO) {
        cart_loaded = false;
        return "Válassz cartridge-et (.COL)";
    }
    uint8_t *ram = emu_machine_ram();
    const char *err = sysrom_load(cv_bios_names, ram + CV_BIOS_OFF, 0x2000);
    if (err) return err;

    memset(&cv, 0, sizeof(cv));
    memset(ram + CV_RAM_OFF, 0, 0x400);
    tms9918_init(&cv.vdp, ram + CV_VRAM_OFF);
    sn76489_init(&cv.psg, CV_CLOCK, CV_CYCLES_PER_FRAME);
    z80bus_map(&cv.bus, 0x0000, 0x2000, ram + CV_BIOS_OFF, NULL);
    z80bus_map(&cv.bus, 0x2000, 0x4000, NULL, NULL);                     // expansion: open
    for (uint32_t a = 0x6000; a < 0x8000; a += 0x400) {
        z80bus_map(&cv.bus, a, 0x400, ram + CV_RAM_OFF, ram + CV_RAM_OFF);
    }
    z80bus_map(&cv.bus, 0x8000, CV_CART_MAX, ram + CV_CART_OFF, NULL);
    cv.bus.in = cv_in;
    cv.bus.out = cv_out;
    cv.joy[0] = cv.joy[1] = 0x7F;
    cv.keypad[0] = cv.keypad[1] = 0x7F;
    Z80Reset(&cv.cpu);
    if (fb0) memset(fb0, 0, 240 * 128);
    if (fb1) memset(fb1, 0, 240 * 128);
    lock_latched = true;
    ready = true;
    return NULL;
}

// Keypad codes (low nibble), as MAME's coleco_paddle_read()
static uint8_t keypad_code(const uint8_t *m) {
    static const struct { uint8_t row, mask, code; } keys[] = {
        {0, 0x08, 0x0A}, {0, 0x40, 0x0D}, {0, 0x04, 0x07}, {0, 0x02, 0x0C}, {0, 0x80, 0x02}, // 0 1 2 3 4
        {0, 0x01, 0x03}, {0, 0x10, 0x0E}, {1, 0x80, 0x05}, {1, 0x02, 0x01}, {1, 0x04, 0x0B}, // 5 6 7 8 9
        {7, 0x40, 0x06}, {1, 0x10, 0x09},                                                    // # (=), *
    };
    uint8_t data = 0x0F;
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        if (m[keys[i].row] & keys[i].mask) data &= keys[i].code;
    }
    return data;
}

static void update_controllers(const uint8_t *m) {
    for (int p = 0; p < 2; p++) {
        uint8_t j = m[8 + p];
        uint8_t joy = 0x7F;
        if (j & 0x02) joy &= ~0x01;                              // up
        if (j & 0x20) joy &= ~0x02;                              // right
        if (j & 0x04) joy &= ~0x04;                              // down
        if (j & 0x40) joy &= ~0x08;                              // left
        if ((j & 0x08) || (p == 0 && (m[5] & 0x40))) joy &= ~0x40; // left button: FIRE / É
        cv.joy[p] = joy;

        bool right_btn = (j & 0x10) || (p == 0 && (m[5] & 0x08)); // right button: ACC / Á
        uint8_t kp = (p == 0) ? keypad_code(m) : 0x0F;
        cv.keypad[p] = (uint8_t)((right_btn ? 0x00 : 0x40) | 0x30 | kp);
    }
}

void coleco_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix) {
    if (tvc_matrix[6] & 0x20) {                                 // LOCK: cartridge selector
        if (!lock_latched) {
            lock_latched = true;
            commander_open_mode(COMMANDER_MODE_COLECO);
            return;
        }
    } else {
        lock_latched = false;
    }
    if (!ready) return;

    update_controllers(tvc_matrix);

    // The VDP frame interrupt is wired to NMI (edge triggered)
    int done = 0;
    for (int line = 0; line < CV_LINES; line++) {
        if (line < 192) tms9918_line(&cv.vdp, line, fb);
        if (line == 192) tms9918_vblank(&cv.vdp, fb);
        bool irq = tms9918_irq(&cv.vdp);
        if (irq && !cv.nmi_line) Z80NonMaskableInterrupt(&cv.cpu, &cv);
        cv.nmi_line = irq;
        cv.frame_cycle_base = done;
        int target = (line + 1) * CV_CYCLES_PER_LINE;
        if (target > done) done += Z80Emulate(&cv.cpu, target - done, &cv);
    }

    sn76489_end_frame(&cv.psg, cv.psg_buf);
    if (audio_buf) {
        for (int i = 0; i < SN_SAMPLES_PER_FRAME; i++) {
            uint32_t v = (uint32_t)(32768 + cv.psg_buf[i]);     // 16-bit DAC
            audio_buf[i] = ((v >> 8) << 16) | (v & 0xFF);
        }
    }
}
