// Sega SG-1000 emulation (memory and I/O map after the Sega SG-1000 /
// SC-3000 documentation and MAME's sega/sg1000.cpp).

#include "sg1000.h"
#include "z80emu.h"
#include "z80bus.h"
#include "emu_mem.h"
#include "tms9918.h"
#include "sn76489.h"
#include "commander.h"

#include <string.h>

#define SG_CLOCK            3546893                 // PAL
#define SG_CYCLES_PER_LINE  228
#define SG_LINES            313
#define SG_CYCLES_PER_FRAME (SG_CYCLES_PER_LINE * SG_LINES)   // 71364

// Machine RAM layout (emu_mem.h)
#define SG_ROM_OFF   0x00000    // cartridge, up to 48 kB
#define SG_ROM_MAX   0xC000
#define SG_RAM_OFF   0x0C000    // 1 kB work RAM
#define SG_VRAM_OFF  0x10000    // 16 kB video RAM

typedef struct {
    z80_bus_t bus;              // must be first (z80emu context)
    Z80_STATE cpu;
    tms9918_t vdp;
    sn76489_t psg;
    int16_t psg_buf[SN_SAMPLES_PER_FRAME];
    int frame_cycle_base;       // cycles already run in this frame (for audio timing)
    uint8_t pad_dc, pad_dd;
} sg_t;

static sg_t sg;
static bool cart_loaded = false;
static bool ready = false;
static bool lock_latched = true;
static bool pause_latched = false;

static uint8_t sg_in(z80_bus_t *bus, uint16_t port) {
    sg_t *s = (sg_t *)bus;
    switch (port & 0xC0) {
        case 0x80: return (port & 1) ? tms9918_read_status(&s->vdp) : tms9918_read_data(&s->vdp);
        case 0xC0: return (port & 1) ? s->pad_dd : s->pad_dc;
        default:   return 0xFF;
    }
}

static void sg_out(z80_bus_t *bus, uint16_t port, uint8_t val, int cycles) {
    sg_t *s = (sg_t *)bus;
    switch (port & 0xC0) {
        case 0x40: sn76489_write(&s->psg, val, s->frame_cycle_base + cycles, s->psg_buf); break;
        case 0x80: if (port & 1) tms9918_write_ctrl(&s->vdp, val); else tms9918_write_data(&s->vdp, val); break;
        default: break;
    }
}

static void map_memory(void) {
    uint8_t *ram = emu_machine_ram();
    z80bus_map(&sg.bus, 0x0000, SG_ROM_MAX, ram + SG_ROM_OFF, NULL);
    for (uint32_t a = 0xC000; a < 0x10000; a += 0x400) {               // 1 kB RAM, mirrored
        z80bus_map(&sg.bus, a, 0x400, ram + SG_RAM_OFF, ram + SG_RAM_OFF);
    }
}

const char *sg1000_load_cart(const uint8_t *rom, size_t size) {
    if (size == 0 || size > SG_ROM_MAX) return "Hibás méretű cartridge";
    uint8_t *ram = emu_machine_ram();
    emu_machine_ram_claim(EMU_OWNER_SG1000);
    memset(ram + SG_ROM_OFF, 0xFF, SG_ROM_MAX);
    memcpy(ram + SG_ROM_OFF, rom, size);
    // Smaller ROMs repeat in the cartridge area (incomplete address decoding)
    if (size <= 0x4000 && (size & (size - 1)) == 0) {
        for (size_t o = size; o < SG_ROM_MAX; o += size) memcpy(ram + SG_ROM_OFF + o, rom, size);
    }
    cart_loaded = true;
    return sg1000_start(NULL, NULL);
}

bool sg1000_has_cart(void) {
    return cart_loaded && emu_machine_ram_owner() == EMU_OWNER_SG1000;
}

const char *sg1000_start(uint8_t *fb0, uint8_t *fb1) {
    ready = false;
    if (!sg1000_has_cart()) {
        cart_loaded = false;
        return "Válassz cartridge-et (.SG)";
    }
    uint8_t *ram = emu_machine_ram();
    memset(&sg, 0, sizeof(sg));
    memset(ram + SG_RAM_OFF, 0, 0x400);
    tms9918_init(&sg.vdp, ram + SG_VRAM_OFF);
    sn76489_init(&sg.psg, SG_CLOCK, SG_CYCLES_PER_FRAME);
    map_memory();
    sg.bus.in = sg_in;
    sg.bus.out = sg_out;
    sg.pad_dc = sg.pad_dd = 0xFF;
    Z80Reset(&sg.cpu);
    if (fb0) memset(fb0, 0, 240 * 128);
    if (fb1) memset(fb1, 0, 240 * 128);
    lock_latched = true;
    ready = true;
    return NULL;
}

static void update_pads(const uint8_t *m) {
    uint8_t j1 = m[8], j2 = m[9];
    uint8_t b1a = (j1 & 0x08) || (m[5] & 0x40);            // FIRE or É
    uint8_t b1b = (j1 & 0x10) || (m[5] & 0x08);            // ACC or Á
    uint8_t dc = 0xFF, dd = 0xFF;
    if (j1 & 0x02) dc &= ~0x01;                            // up
    if (j1 & 0x04) dc &= ~0x02;                            // down
    if (j1 & 0x40) dc &= ~0x04;                            // left
    if (j1 & 0x20) dc &= ~0x08;                            // right
    if (b1a) dc &= ~0x10;
    if (b1b) dc &= ~0x20;
    if (j2 & 0x02) dc &= ~0x40;
    if (j2 & 0x04) dc &= ~0x80;
    if (j2 & 0x40) dd &= ~0x01;
    if (j2 & 0x20) dd &= ~0x02;
    if (j2 & 0x08) dd &= ~0x04;
    if (j2 & 0x10) dd &= ~0x08;
    sg.pad_dc = dc;
    sg.pad_dd = dd;
}

void sg1000_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix) {
    if (tvc_matrix[6] & 0x20) {                            // LOCK: cartridge selector
        if (!lock_latched) {
            lock_latched = true;
            commander_open_mode(COMMANDER_MODE_SG1000);
            return;
        }
    } else {
        lock_latched = false;
    }
    if (!ready) return;

    update_pads(tvc_matrix);
    if (tvc_matrix[5] & 0x10) {                            // RETURN: PAUSE (NMI)
        if (!pause_latched) {
            pause_latched = true;
            Z80NonMaskableInterrupt(&sg.cpu, &sg);
        }
    } else {
        pause_latched = false;
    }

    // Line by line: the frame interrupt comes at the start of the blanking
    // (line 192). The VDP holds /INT low until the status register is read,
    // so a pending interrupt is offered again on every line (taken once the
    // CPU enables interrupts).
    int done = 0;
    for (int line = 0; line < SG_LINES; line++) {
        if (line < 192) tms9918_line(&sg.vdp, line, fb);
        if (line == 192) tms9918_vblank(&sg.vdp, fb);
        if (tms9918_irq(&sg.vdp) && sg.cpu.iff1) Z80Interrupt(&sg.cpu, 0xFF, &sg);
        sg.frame_cycle_base = done;
        int target = (line + 1) * SG_CYCLES_PER_LINE;
        if (target > done) done += Z80Emulate(&sg.cpu, target - done, &sg);
    }

    sn76489_end_frame(&sg.psg, sg.psg_buf);
    if (audio_buf) {
        for (int i = 0; i < SN_SAMPLES_PER_FRAME; i++) {
            uint32_t v = (uint32_t)(32768 + sg.psg_buf[i]);     // 16-bit DAC
            audio_buf[i] = ((v >> 8) << 16) | (v & 0xFF);
        }
    }
}
