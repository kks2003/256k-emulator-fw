// Sega Master System / Game Gear. Memory map, mappers and I/O ports after the
// SMS Power! development wiki and Charles MacDonald's documents.

#include "sms.h"
#include "sms_vdp.h"
#include "z80emu.h"
#include "z80bus.h"
#include "emu_mem.h"
#include "sn76489.h"
#include "commander.h"
#include "cartsave.h"

#include <string.h>

#define SMS_CLOCK            3546893                // PAL
#define SMS_CYCLES_PER_LINE  228
#define SMS_LINES            313
#define SMS_CYCLES_PER_FRAME (SMS_CYCLES_PER_LINE * SMS_LINES)

// Machine RAM layout (emu_mem.h)
#define SMS_RAM_OFF      0x00000    // 8 kB work RAM (0xC000-0xFFFF, mirrored)
#define SMS_CARTRAM_OFF  0x02000    // 32 kB cartridge RAM (battery RAM, see cartsave.h)
#define SMS_CARTRAM_SIZE 0x08000
#define SMS_VRAM_OFF     0x10000    // 16 kB video RAM

#define SMS_ROM_MAX      (512u << 10)

typedef struct {
    z80_bus_t bus;                  // must be first (z80emu context)
    Z80_STATE cpu;
    sms_vdp_t vdp;
    sn76489_t psg;
    int16_t psg_buf[SN_SAMPLES_PER_FRAME];
    int frame_cycle_base;
    int line;
    uint8_t pad_dc, pad_dd;
    uint8_t io_ctrl;
    bool start_button;              // Game Gear START
    uint8_t mapper[4];              // 0xFFFC..0xFFFF
    bool codemasters;
} sms_t;

static sms_t sms;
static const uint8_t *rom_data;
static size_t rom_banks;            // 16 kB banks
static bool cart_loaded = false;
static bool cart_gg = false;
static bool ready = false;
static bool lock_latched = true;
static bool pause_latched = false;

static const uint8_t *bank_ptr(uint8_t bank) {
    return rom_data + (size_t)(bank % rom_banks) * 0x4000u;
}

static void map_banks(void) {
    uint8_t *ram = emu_machine_ram();
    if (sms.codemasters) {
        z80bus_map(&sms.bus, 0x0000, 0x4000, bank_ptr(sms.mapper[1]), NULL);
    } else {
        z80bus_map(&sms.bus, 0x0000, 0x0400, rom_data, NULL);          // first 1 kB fixed
        z80bus_map(&sms.bus, 0x0400, 0x3C00, bank_ptr(sms.mapper[1]) + 0x400, NULL);
    }
    z80bus_map(&sms.bus, 0x4000, 0x4000, bank_ptr(sms.mapper[2]), NULL);
    if (!sms.codemasters && (sms.mapper[0] & 0x08)) {                  // cartridge RAM
        uint8_t *cr = ram + SMS_CARTRAM_OFF + ((sms.mapper[0] & 0x04) ? 0x4000 : 0);
        z80bus_map(&sms.bus, 0x8000, 0x4000, cr, cr);
        cartsave_sms.touched = true;
    } else {
        z80bus_map(&sms.bus, 0x8000, 0x4000, bank_ptr(sms.mapper[3]), NULL);
    }
}

static void sms_rom_write(z80_bus_t *bus, uint16_t addr, uint8_t val) {
    (void)bus;
    if (addr >= 0xC000) {                     // top 1 kB of RAM: also the mapper registers
        emu_machine_ram()[SMS_RAM_OFF + (addr & 0x1FFF)] = val;
        if (addr >= 0xFFFC && !sms.codemasters) {
            sms.mapper[addr & 3] = val;
            map_banks();
        }
        return;
    }
    if (sms.codemasters && (addr & 0x3FFF) == 0) {
        sms.mapper[1 + (addr >> 14)] = val;
        map_banks();
    }
}

static uint8_t sms_in(z80_bus_t *bus, uint16_t port) {
    sms_t *s = (sms_t *)bus;
    uint8_t p = (uint8_t)port;
    if (s->vdp.gg && p <= 0x06) {
        if (p == 0) return (uint8_t)((s->start_button ? 0x00 : 0x80) | 0x40);  // export model
        return (p == 1) ? 0x7F : 0xFF;
    }
    switch (p & 0xC1) {
        case 0x40: return sms_vdp_vcounter(s->line);
        case 0x41: {
            int c = bus->in_cycles;
            if (c > SMS_CYCLES_PER_LINE) c = SMS_CYCLES_PER_LINE;
            return (uint8_t)((c * 342 / SMS_CYCLES_PER_LINE) >> 1);
        }
        case 0x80: return sms_vdp_read_data(&s->vdp);
        case 0x81: return sms_vdp_read_status(&s->vdp);
        case 0xC0: return s->pad_dc;
        case 0xC1: {
            // TH pins: when set as outputs (port 0x3F), an export console
            // reads back the output level (region check of the games)
            uint8_t dd = s->pad_dd | 0xC0;
            if (!(s->io_ctrl & 0x02) && !(s->io_ctrl & 0x20)) dd &= ~0x40;
            if (!(s->io_ctrl & 0x08) && !(s->io_ctrl & 0x80)) dd &= ~0x80;
            return dd;
        }
        default: return 0xFF;
    }
}

static void sms_out(z80_bus_t *bus, uint16_t port, uint8_t val, int cycles) {
    sms_t *s = (sms_t *)bus;
    uint8_t p = (uint8_t)port;
    if (s->vdp.gg && p <= 0x06) return;     // Game Gear serial / stereo ports
    switch (p & 0xC1) {
        case 0x01: s->io_ctrl = val; break;
        case 0x40: case 0x41: sn76489_write(&s->psg, val, s->frame_cycle_base + cycles, s->psg_buf); break;
        case 0x80: sms_vdp_write_data(&s->vdp, val); break;
        case 0x81: sms_vdp_write_ctrl(&s->vdp, val); break;
        default: break;                     // 0x3E memory control: BIOS only
    }
}

// Codemasters cartridges have their own header (checksum and its complement)
static bool is_codemasters(const uint8_t *rom, size_t size) {
    if (size < 0x8000) return false;
    uint16_t sum = (uint16_t)(rom[0x7FE6] | rom[0x7FE7] << 8);
    uint16_t inv = (uint16_t)(rom[0x7FE8] | rom[0x7FE9] << 8);
    return sum != 0 && (uint16_t)(sum + inv) == 0;
}

const char *sms_load_cart(const uint8_t *rom, size_t size, bool game_gear) {
    cart_loaded = false;                                                // its PSRAM area was overwritten
    if ((size & 0x3FFF) == 512) { rom += 512; size -= 512; }            // copier header
    if (size < 0x2000 || size > SMS_ROM_MAX) return "Hibás méretű cartridge";
    emu_machine_ram_claim(EMU_OWNER_SMS);
    rom_data = rom;
    rom_banks = (size + 0x3FFF) / 0x4000;
    cart_loaded = true;
    cart_gg = game_gear;
    memset(emu_machine_ram() + SMS_CARTRAM_OFF, 0, SMS_CARTRAM_SIZE);   // (kept by a restart)
    return sms_start(game_gear, NULL, NULL);
}

void sms_eject(void) {
    cart_loaded = false;
    ready = false;
}

uint8_t *sms_battery_ram(size_t *size) {
    *size = SMS_CARTRAM_SIZE;
    return emu_machine_ram() + SMS_CARTRAM_OFF;
}

const char *sms_start(bool game_gear, uint8_t *fb0, uint8_t *fb1) {
    ready = false;
    if (!cart_loaded || cart_gg != game_gear || emu_machine_ram_owner() != EMU_OWNER_SMS) {
        cart_loaded = false;
        return game_gear ? "Válassz cartridge-et (.GG)" : "Válassz cartridge-et (.SMS)";
    }
    uint8_t *ram = emu_machine_ram();
    memset(&sms, 0, sizeof(sms));
    memset(ram + SMS_RAM_OFF, 0, 0x2000);
    sms_vdp_init(&sms.vdp, ram + SMS_VRAM_OFF, game_gear);
    sn76489_init(&sms.psg, SMS_CLOCK, SMS_CYCLES_PER_FRAME);
    sn76489_set_sega(&sms.psg);

    sms.codemasters = is_codemasters(rom_data, rom_banks * 0x4000);
    sms.mapper[0] = 0;
    sms.mapper[1] = 0;
    sms.mapper[2] = 1;
    sms.mapper[3] = sms.codemasters ? 0 : 2;
    map_banks();
    for (uint32_t a = 0xC000; a < 0xFC00; a += 0x400) {
        uint8_t *p = ram + SMS_RAM_OFF + (a & 0x1C00);
        z80bus_map(&sms.bus, a, 0x400, p, p);
    }
    z80bus_map(&sms.bus, 0xFC00, 0x400, ram + SMS_RAM_OFF + 0x1C00, NULL);   // + mapper regs
    sms.bus.in = sms_in;
    sms.bus.out = sms_out;
    sms.bus.rom_write = sms_rom_write;
    sms.pad_dc = sms.pad_dd = 0xFF;
    sms.io_ctrl = 0xFF;
    Z80Reset(&sms.cpu);
    sms.cpu.registers.word[Z80_SP] = 0xDFF0;   // as the BIOS leaves it
    if (fb0) memset(fb0, 0, 240 * 128);
    if (fb1) memset(fb1, 0, 240 * 128);
    lock_latched = true;
    ready = true;
    return NULL;
}

static void update_pads(const uint8_t *m) {
    uint8_t j1 = m[8], j2 = m[9];
    uint8_t dc = 0xFF, dd = 0xFF;
    if (j1 & 0x02) dc &= ~0x01;                            // up
    if (j1 & 0x04) dc &= ~0x02;                            // down
    if (j1 & 0x40) dc &= ~0x04;                            // left
    if (j1 & 0x20) dc &= ~0x08;                            // right
    if ((j1 & 0x08) || (m[5] & 0x40)) dc &= ~0x10;         // button 1: FIRE / É
    if ((j1 & 0x10) || (m[5] & 0x08)) dc &= ~0x20;         // button 2: ACC / Á
    if (j2 & 0x02) dc &= ~0x40;
    if (j2 & 0x04) dc &= ~0x80;
    if (j2 & 0x40) dd &= ~0x01;
    if (j2 & 0x20) dd &= ~0x02;
    if (j2 & 0x08) dd &= ~0x04;
    if (j2 & 0x10) dd &= ~0x08;
    sms.pad_dc = dc;
    sms.pad_dd = dd;
}

void sms_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix) {
    if (tvc_matrix[6] & 0x20) {                            // LOCK: cartridge selector
        if (!lock_latched) {
            lock_latched = true;
            commander_open_mode(cart_gg ? COMMANDER_MODE_GG : COMMANDER_MODE_SMS);
            return;
        }
    } else {
        lock_latched = false;
    }
    if (!ready) return;

    update_pads(tvc_matrix);
    bool ret = (tvc_matrix[5] & 0x10) != 0;                // RETURN
    if (sms.vdp.gg) {
        sms.start_button = ret;
    } else if (ret) {                                      // SMS PAUSE: NMI
        if (!pause_latched) {
            pause_latched = true;
            Z80NonMaskableInterrupt(&sms.cpu, &sms);
        }
    } else {
        pause_latched = false;
    }

    int done = 0;
    for (int line = 0; line < SMS_LINES; line++) {
        sms.line = line;
        sms_vdp_line(&sms.vdp, line, fb);
        if (sms_vdp_irq(&sms.vdp) && sms.cpu.iff1) Z80Interrupt(&sms.cpu, 0xFF, &sms);
        sms.frame_cycle_base = done;
        int target = (line + 1) * SMS_CYCLES_PER_LINE;
        if (target > done) done += Z80Emulate(&sms.cpu, target - done, &sms);
    }

    if (!sms.codemasters && (sms.mapper[0] & 0x08)) cartsave_sms.touched = true;   // still mapped

    sn76489_end_frame(&sms.psg, sms.psg_buf);
    if (audio_buf) {
        for (int i = 0; i < SN_SAMPLES_PER_FRAME; i++) {
            uint32_t v = (uint32_t)(32768 + sms.psg_buf[i]);  // 16-bit DAC
            audio_buf[i] = ((v >> 8) << 16) | (v & 0xFF);
        }
    }
}
