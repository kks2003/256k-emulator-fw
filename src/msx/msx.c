// MSX1 emulation with C-BIOS. Slot layout as openMSX's C-BIOS_MSX1_EU
// configuration; PPI, PSG port A/B and keyboard matrix after the MSX
// Technical Handbook; MegaROM mapper detection as openMSX's ROM type guess.

#include "msx.h"
#include "z80emu.h"
#include "z80bus.h"
#include "emu_mem.h"
#include "tms9918.h"
#include "ay8912.h"
#include "commander.h"
#include "../../lib/cbios/cbios_rom.h"

#include <string.h>

#define MSX_CLOCK            3579545
#define MSX_CYCLES_PER_LINE  228
#define MSX_LINES            313                 // 50 Hz
#define MSX_CYCLES_PER_FRAME (MSX_CYCLES_PER_LINE * MSX_LINES)
#define MSX_PSG_CLOCK        (MSX_CLOCK / 2)

// Machine RAM layout (emu_mem.h)
#define MSX_RAM_OFF   0x00000   // 64 kB main RAM (slot 3)
#define MSX_VRAM_OFF  0x10000   // 16 kB video RAM

#define MSX_CART_MAX  (512u << 10)

enum { MAP_NONE, MAP_PLAIN, MAP_KONAMI, MAP_KONAMI_SCC, MAP_ASCII8, MAP_ASCII16 };

typedef struct {
    z80_bus_t bus;              // must be first (z80emu context)
    Z80_STATE cpu;
    tms9918_t vdp;
    ay_t psg;
    uint16_t psg_buf[AY_SAMPLES_PER_FRAME];
    int frame_cycle_base;
    uint8_t slot_reg;           // PPI port A (0xA8)
    uint8_t ppi_c;              // PPI port C (0xAA): keyboard row, click, ...
    uint8_t kbd[11];            // keyboard rows (active low)
    uint8_t joy[2];             // PSG port A values for joystick 1 / 2 (active low)
    uint8_t bank[4];            // cartridge 8 kB banks at 0x4000/0x6000/0x8000/0xA000
} msx_t;

static msx_t msx;
static const uint8_t *cart = NULL;
static uint32_t cart_size = 0;
static int cart_mapper = MAP_NONE;
static uint32_t cart_base = 0x4000;   // plain ROMs: start address
static bool ready = false;
static bool lock_latched = true;

// -----------------------------------------------------------------------------
// Memory map
// -----------------------------------------------------------------------------
// Slot 1 (cartridge): pointer for the 8 kB block at addr (0x0000..0xE000), or NULL
static const uint8_t *cart_block(uint32_t addr) {
    if (!cart || cart_mapper == MAP_NONE) return NULL;
    if (cart_mapper == MAP_PLAIN) {
        if (cart_size <= 0x4000) {                          // 8/16 kB: mirrored
            return cart + (addr & (cart_size - 1) & ~0x1FFFu);
        }
        if (addr < cart_base || addr >= cart_base + cart_size) return NULL;
        return cart + (addr - cart_base);
    }
    if (addr < 0x4000 || addr >= 0xC000) return NULL;       // MegaROMs: 0x4000-0xBFFF
    uint32_t nbanks = cart_size >> 13;
    uint32_t b = msx.bank[(addr - 0x4000) >> 13] % nbanks;
    return cart + (b << 13);
}

static void map_page(int page) {
    uint32_t base = (uint32_t)page << 14;
    uint8_t slot = (msx.slot_reg >> (page * 2)) & 3;
    uint8_t *ram = emu_machine_ram() + MSX_RAM_OFF;
    switch (slot) {
        case 0:                                             // C-BIOS
            if (page < 2) z80bus_map(&msx.bus, base, 0x4000, cbios_main + base, NULL);
            else if (page == 2) z80bus_map(&msx.bus, base, 0x4000, cbios_logo, NULL);
            else z80bus_map(&msx.bus, base, 0x4000, NULL, NULL);
            break;
        case 1:                                             // cartridge
            for (uint32_t half = 0; half < 2; half++) {
                uint32_t a = base + half * 0x2000;
                z80bus_map(&msx.bus, a, 0x2000, cart_block(a), NULL);
            }
            break;
        case 3:                                             // 64 kB RAM
            z80bus_map(&msx.bus, base, 0x4000, ram + base, ram + base);
            break;
        default:
            z80bus_map(&msx.bus, base, 0x4000, NULL, NULL);
            break;
    }
}

static void map_all(void) {
    for (int p = 0; p < 4; p++) map_page(p);
}

// Writes to ROM pages: cartridge bank switching
static void msx_rom_write(z80_bus_t *bus, uint16_t a, uint8_t v) {
    (void)bus;
    int page = a >> 14;
    if (((msx.slot_reg >> (page * 2)) & 3) != 1) return;
    int sel = -1, sel2 = -1;
    switch (cart_mapper) {
        case MAP_KONAMI:
            if (a >= 0x6000 && a < 0x8000) sel = 1;
            else if (a >= 0x8000 && a < 0xA000) sel = 2;
            else if (a >= 0xA000 && a < 0xC000) sel = 3;
            break;
        case MAP_KONAMI_SCC:
            if ((a & 0xF800) == 0x5000) sel = 0;
            else if ((a & 0xF800) == 0x7000) sel = 1;
            else if ((a & 0xF800) == 0x9000) sel = 2;
            else if ((a & 0xF800) == 0xB000) sel = 3;
            break;
        case MAP_ASCII8:
            if (a >= 0x6000 && a < 0x8000) sel = (a >> 11) & 3;   // 6000/6800/7000/7800
            break;
        case MAP_ASCII16:
            if ((a & 0xF800) == 0x6000) { msx.bank[0] = (uint8_t)(v * 2); msx.bank[1] = (uint8_t)(v * 2 + 1); sel2 = 1; }
            else if ((a & 0xF800) == 0x7000) { msx.bank[2] = (uint8_t)(v * 2); msx.bank[3] = (uint8_t)(v * 2 + 1); sel2 = 1; }
            break;
        default:
            return;
    }
    if (sel >= 0) msx.bank[sel] = v;
    if (sel >= 0 || sel2 >= 0) {
        for (int p = 1; p <= 2; p++) {
            if (((msx.slot_reg >> (p * 2)) & 3) == 1) map_page(p);
        }
    }
}

// -----------------------------------------------------------------------------
// I/O
// -----------------------------------------------------------------------------
static uint8_t msx_in(z80_bus_t *bus, uint16_t port) {
    msx_t *m = (msx_t *)bus;
    switch (port & 0xFF) {
        case 0x98: return tms9918_read_data(&m->vdp);
        case 0x99: return tms9918_read_status(&m->vdp);
        case 0xA2:
            if (m->psg.sel == 14) {                         // port A: joystick + cassette
                int j = (m->psg.reg[15] & 0x40) ? 1 : 0;
                return (uint8_t)(m->joy[j] | 0x40);         // bit 6: international keyboard
            }
            return ay_read(&m->psg);
        case 0xA8: return m->slot_reg;
        case 0xA9: return ((m->ppi_c & 0x0F) < 11) ? m->kbd[m->ppi_c & 0x0F] : 0xFF;
        case 0xAA: return m->ppi_c;
        default:   return 0xFF;
    }
}

static void msx_out(z80_bus_t *bus, uint16_t port, uint8_t val, int cycles) {
    msx_t *m = (msx_t *)bus;
    switch (port & 0xFF) {
        case 0x98: tms9918_write_data(&m->vdp, val); break;
        case 0x99: tms9918_write_ctrl(&m->vdp, val); break;
        case 0xA0: ay_select(&m->psg, val); break;
        case 0xA1: ay_write(&m->psg, val, m->frame_cycle_base + cycles, m->psg_buf); break;
        case 0xA8: m->slot_reg = val; map_all(); break;
        case 0xAA: m->ppi_c = val; break;
        case 0xAB:                                          // PPI control: port C bit set/reset
            if (!(val & 0x80)) {
                uint8_t bit = (val >> 1) & 7;
                if (val & 1) m->ppi_c |= (uint8_t)(1u << bit);
                else m->ppi_c &= (uint8_t)~(1u << bit);
            }
            break;
        default: break;
    }
}

// -----------------------------------------------------------------------------
// Keyboard: TVC matrix position -> MSX row / bit (international layout)
// -----------------------------------------------------------------------------
typedef struct { uint8_t row, mask, mrow, mbit; } keymap_t;

static const keymap_t msx_keymap[] = {
    // digits (MSX row 0: 0..7, row 1: 8 9)
    {0, 0x08, 0, 0}, {0, 0x40, 0, 1}, {0, 0x04, 0, 2}, {0, 0x02, 0, 3}, {0, 0x80, 0, 4},
    {0, 0x01, 0, 5}, {0, 0x10, 0, 6}, {1, 0x80, 0, 7}, {1, 0x02, 1, 0}, {1, 0x04, 1, 1},
    // letters (row 2: A B, row 3: C..J, row 4: K..R, row 5: S..Z)
    {4, 0x40, 2, 6}, {6, 0x01, 2, 7}, {6, 0x02, 3, 0}, {4, 0x02, 3, 1}, {2, 0x02, 3, 2},
    {4, 0x80, 3, 3}, {4, 0x01, 3, 4}, {4, 0x10, 3, 5}, {3, 0x02, 3, 6}, {5, 0x80, 3, 7},
    {5, 0x02, 4, 0}, {5, 0x04, 4, 1}, {7, 0x80, 4, 2}, {6, 0x10, 4, 3}, {3, 0x04, 4, 4},
    {3, 0x40, 4, 5}, {2, 0x40, 4, 6}, {2, 0x80, 4, 7}, {4, 0x04, 5, 0}, {2, 0x01, 5, 1},
    {3, 0x80, 5, 2}, {6, 0x80, 5, 3}, {2, 0x04, 5, 4}, {6, 0x04, 5, 5}, {6, 0x40, 5, 6},
    {2, 0x10, 5, 7},
    // punctuation
    {7, 0x02, 2, 2}, {7, 0x04, 2, 3}, {7, 0x40, 1, 3}, {2, 0x08, 1, 7},   // , . = ;
    {3, 0x10, 1, 5}, {3, 0x01, 1, 6}, {4, 0x08, 1, 4},                     // [ ] backslash
    // control keys
    {6, 0x08, 6, 0}, {7, 0x10, 6, 1}, {7, 0x01, 6, 2},                     // SHIFT CTRL GRAPH(ALT)
    {1, 0x40, 6, 5}, {1, 0x08, 6, 6}, {1, 0x20, 6, 7}, {3, 0x08, 7, 0}, {3, 0x20, 7, 1}, // F1..F5
    {7, 0x08, 7, 2}, {0, 0x20, 7, 3}, {1, 0x01, 7, 4}, {5, 0x01, 7, 5}, {5, 0x10, 7, 7}, // ESC TAB STOP BS RET
    {7, 0x20, 8, 0}, {8, 0x01, 8, 2},                                      // SPACE INS
    // built-in joystick -> cursor keys, FIRE -> SPACE
    {8, 0x40, 8, 4}, {8, 0x02, 8, 5}, {8, 0x04, 8, 6}, {8, 0x20, 8, 7}, {8, 0x08, 8, 0},
};

static void update_inputs(const uint8_t *m) {
    memset(msx.kbd, 0xFF, sizeof(msx.kbd));
    for (size_t i = 0; i < sizeof(msx_keymap) / sizeof(msx_keymap[0]); i++) {
        if (m[msx_keymap[i].row] & msx_keymap[i].mask) msx.kbd[msx_keymap[i].mrow] &= (uint8_t)~(1u << msx_keymap[i].mbit);
    }
    for (int p = 0; p < 2; p++) {
        uint8_t j = m[8 + p];
        uint8_t v = 0xBF;                                    // bit 7: cassette in
        if (j & 0x02) v &= ~0x01;
        if (j & 0x04) v &= ~0x02;
        if (j & 0x40) v &= ~0x04;
        if (j & 0x20) v &= ~0x08;
        if ((j & 0x08) || (p == 0 && (m[5] & 0x40))) v &= ~0x10;   // trigger A: FIRE / É
        if ((j & 0x10) || (p == 0 && (m[5] & 0x08))) v &= ~0x20;   // trigger B: ACC / Á
        msx.joy[p] = v & 0x3F;
    }
}

// -----------------------------------------------------------------------------
// Cartridges
// -----------------------------------------------------------------------------
static int guess_mapper(const uint8_t *r, uint32_t size) {
    int votes[6] = {0};
    for (uint32_t i = 0; i + 2 < size; i++) {
        if (r[i] != 0x32) continue;                          // LD (nnnn),A
        uint16_t a = (uint16_t)(r[i + 1] | (r[i + 2] << 8));
        switch (a) {
            case 0x5000: case 0x9000: case 0xB000: votes[MAP_KONAMI_SCC]++; break;
            case 0x4000: case 0x8000: case 0xA000: votes[MAP_KONAMI]++; break;
            case 0x6800: case 0x7800: votes[MAP_ASCII8]++; break;
            case 0x6000: votes[MAP_KONAMI]++; votes[MAP_ASCII8]++; votes[MAP_ASCII16]++; break;
            case 0x7000: votes[MAP_KONAMI_SCC]++; votes[MAP_ASCII8]++; votes[MAP_ASCII16]++; break;
            case 0x77FF: votes[MAP_ASCII16]++; break;
            default: break;
        }
    }
    if (votes[MAP_ASCII8]) votes[MAP_ASCII8]--;              // as openMSX: prefer the others on a tie
    int best = MAP_KONAMI_SCC;
    for (int t = MAP_KONAMI; t <= MAP_ASCII16; t++) {
        if (votes[t] > votes[best]) best = t;
    }
    return best;
}

const char *msx_load_cart(const uint8_t *rom, size_t size) {
    cart = NULL;                                             // its PSRAM area was overwritten
    cart_mapper = MAP_NONE;
    if (size < 0x2000 || size > MSX_CART_MAX) return "Hibás méretű ROM (8k-512k)";
    if (size & 0x1FFF) return "Méret: nem 8k többszöröse";
    cart = rom;
    cart_size = (uint32_t)size;
    if (size <= 0x10000) {
        cart_mapper = MAP_PLAIN;
        // Start address: 0x4000, unless the ROM header ("AB") says otherwise
        uint16_t init = (uint16_t)(rom[2] | (rom[3] << 8));
        if (size <= 0x4000 || (rom[0] == 'A' && rom[1] == 'B' && size <= 0x8000)) {
            cart_base = (size <= 0x4000 && init >= 0x8000) ? 0x8000 : 0x4000;
        } else {
            cart_base = 0x0000;                              // 48 / 64 kB images
        }
    } else {
        cart_mapper = guess_mapper(rom, cart_size);
    }
    emu_machine_ram_claim(EMU_OWNER_MSX);
    return msx_start(NULL, NULL);
}

const char *msx_start(uint8_t *fb0, uint8_t *fb1) {
    ready = false;
    uint8_t *ram = emu_machine_ram();
    if (emu_machine_ram_owner() != EMU_OWNER_MSX) {          // another machine ran meanwhile: its
        cart = NULL;                                         // files may have replaced the cartridge
        cart_mapper = MAP_NONE;
    }
    emu_machine_ram_claim(EMU_OWNER_MSX);
    memset(&msx, 0, sizeof(msx));
    memset(ram + MSX_RAM_OFF, 0, 0x10000);
    tms9918_init(&msx.vdp, ram + MSX_VRAM_OFF);
    ay_init(&msx.psg, MSX_PSG_CLOCK, MSX_CYCLES_PER_FRAME);
    msx.bus.in = msx_in;
    msx.bus.out = msx_out;
    msx.bus.rom_write = msx_rom_write;
    msx.slot_reg = 0x00;
    for (int b = 0; b < 4; b++) msx.bank[b] = (uint8_t)b;
    if (cart_mapper == MAP_ASCII8 || cart_mapper == MAP_ASCII16) memset(msx.bank, 0, sizeof(msx.bank));
    if (cart_mapper == MAP_ASCII16) msx.bank[1] = 1, msx.bank[3] = 1;
    map_all();
    memset(msx.kbd, 0xFF, sizeof(msx.kbd));
    msx.joy[0] = msx.joy[1] = 0x3F;
    Z80Reset(&msx.cpu);
    if (fb0) memset(fb0, 0, 240 * 128);
    if (fb1) memset(fb1, 0, 240 * 128);
    lock_latched = true;
    ready = true;
    return NULL;
}

void msx_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix) {
    if (tvc_matrix[6] & 0x20) {                              // LOCK: cartridge selector
        if (!lock_latched) {
            lock_latched = true;
            commander_open_mode(COMMANDER_MODE_MSX);
            return;
        }
    } else {
        lock_latched = false;
    }
    if (!ready) return;

    update_inputs(tvc_matrix);

    // Line by line; the VDP holds /INT until its status is read (IM 1)
    int done = 0;
    for (int line = 0; line < MSX_LINES; line++) {
        if (line < 192) tms9918_line(&msx.vdp, line, fb);
        if (line == 192) tms9918_vblank(&msx.vdp, fb);
        if (tms9918_irq(&msx.vdp) && msx.cpu.iff1) Z80Interrupt(&msx.cpu, 0xFF, &msx);
        msx.frame_cycle_base = done;
        int target = (line + 1) * MSX_CYCLES_PER_LINE;
        if (target > done) done += Z80Emulate(&msx.cpu, target - done, &msx);
    }

    ay_end_frame(&msx.psg, msx.psg_buf);
    if (audio_buf) {
        for (int i = 0; i < AY_SAMPLES_PER_FRAME; i++) {
            uint32_t v = 16384u + 2u * msx.psg_buf[i];       // 16-bit DAC
            audio_buf[i] = ((v >> 8) << 16) | (v & 0xFF);
        }
    }
}
