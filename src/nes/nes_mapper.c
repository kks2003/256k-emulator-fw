// Cartridge boards of the NES (iNES mapper numbers)

#include "nes_int.h"

#define N (*nes)

bool nes_mapper_supported(uint16_t m) {
    static const uint8_t ok[] = { 0, 1, 2, 3, 4, 7, 11, 13, 34, 66, 71, 87, 94, 140, 180, 185, 206 };
    for (size_t i = 0; i < sizeof(ok); i++) if (ok[i] == m) return true;
    return false;
}

static void prg8(int page, int bank) {      // negative: from the end
    int count = (int)(N.prg_size >> 13);
    bank %= count;
    if (bank < 0) bank += count;
    N.prg[page] = N.prg_rom + ((uint32_t)bank << 13);
}
static void prg16(int page, int bank) { prg8(page * 2, bank * 2); prg8(page * 2 + 1, bank * 2 + 1); }
static void prg32(int bank) { prg16(0, bank * 2); prg16(1, bank * 2 + 1); }

static void chr1(int page, uint32_t bank) {
    N.chr[page] = N.chr_rom + (bank % (N.chr_size >> 10)) * 0x400u;
}
static void chr_n(int page, int n, uint32_t bank) {
    for (int i = 0; i < n; i++) chr1(page + i, bank * (uint32_t)n + (uint32_t)i);
}

enum { MIRROR_ONE_A, MIRROR_ONE_B, MIRROR_VERTICAL, MIRROR_HORIZONTAL };
static void mirror(int m) {
    static const uint8_t map[4][4] = { {0, 0, 0, 0}, {1, 1, 1, 1}, {0, 1, 0, 1}, {0, 0, 1, 1} };
    for (int i = 0; i < 4; i++) N.nt[i] = N.vram + 0x400 * (N.four_screen ? i : map[m][i]);
}

// --- 1: MMC1 ---
static void mmc1_update(void) {
    uint8_t ctrl = N.reg[0], c0 = N.reg[1], c1 = N.reg[2], p = N.reg[3];
    mirror(ctrl & 3);
    int outer = (N.prg_size > 0x40000) ? (c0 & 0x10) : 0;       // 512 kB boards
    int bank = p & 0x0F;
    switch ((ctrl >> 2) & 3) {
        case 0: case 1: prg32((outer | bank) >> 1); break;
        case 2: prg16(0, outer); prg16(1, outer | bank); break;
        case 3: prg16(0, outer | bank); prg16(1, outer | 0x0F); break;
    }
    if (ctrl & 0x10) { chr_n(0, 4, c0); chr_n(4, 4, c1); }
    else chr_n(0, 8, c0 >> 1);
    N.wram = N.wram_mem;
    if (N.chr_writable) N.wram += ((c0 >> 2) & 3) * 0x2000;     // boards with 16 / 32 kB RAM
    N.wram_writable = !(p & 0x10);
}

static void mmc1_write(uint16_t addr, uint8_t val) {
    bool again = (N.cyc - N.mmc1_last) == 1;    // read-modify-write: only the first one counts
    N.mmc1_last = N.cyc;
    if (again) return;
    if (val & 0x80) {
        N.reg[4] = 0x10;
        N.reg[0] |= 0x0C;
    } else {
        bool last = N.reg[4] & 1;
        N.reg[4] = (uint8_t)(N.reg[4] >> 1 | (val & 1) << 4);
        if (!last) return;
        N.reg[(addr >> 13) & 3] = N.reg[4];
        N.reg[4] = 0x10;
    }
    mmc1_update();
}

// --- 4 / 206: MMC3 and its predecessor ---
static void mmc3_update(void) {
    uint8_t sel = N.reg[8];
    int swap = (sel & 0x40) ? 2 : 0, inv = (sel & 0x80) ? 4 : 0;
    prg8(swap, N.reg[6]);
    prg8(swap ^ 2, -2);
    prg8(1, N.reg[7]);
    prg8(3, -1);
    chr_n(0 ^ inv, 2, N.reg[0] >> 1);
    chr_n(2 ^ inv, 2, N.reg[1] >> 1);
    for (int i = 0; i < 4; i++) chr1((4 + i) ^ inv, N.reg[2 + i]);
}

static void mmc3_write(uint16_t addr, uint8_t val) {
    if (N.mapper == 206) {
        if (addr >= 0xA000) return;
        if (!(addr & 1)) { N.reg[8] = val & 7; return; }
        N.reg[N.reg[8] & 7] = val & 0x3F;
        mmc3_update();
        return;
    }
    switch (addr & 0xE001) {
        case 0x8000: N.reg[8] = val; mmc3_update(); break;
        case 0x8001: N.reg[N.reg[8] & 7] = val; mmc3_update(); break;
        case 0xA000: mirror((val & 1) ? MIRROR_HORIZONTAL : MIRROR_VERTICAL); break;
        case 0xA001: break;     // RAM protection: left open (some MMC6 games set it differently)
        case 0xC000: N.irq_latch = val; break;
        case 0xC001: N.irq_count = 0; N.irq_reload = true; break;
        case 0xE000: N.irq_enabled = false; N.irq &= (uint8_t)~NES_IRQ_MAPPER; break;
        case 0xE001: N.irq_enabled = true; break;
    }
}

void nes_mapper_a12_rise(uint32_t dot) {
    if (N.mapper != 4) return;
    if (N.irq_count == 0 || N.irq_reload) {
        N.irq_count = N.irq_latch;
        N.irq_reload = false;
    } else {
        N.irq_count--;
    }
    if (N.irq_count == 0 && N.irq_enabled) nes_raise_irq(nes, NES_IRQ_MAPPER, dot);
}

void nes_mapper_write(uint16_t addr, uint8_t val) {
    nes_ppu_split();
    switch (N.mapper) {
        case 1: mmc1_write(addr, val); break;
        case 2: prg16(0, val); break;                                       // UxROM
        case 3: case 185: chr_n(0, 8, val); break;                          // CNROM
        case 4: case 206: mmc3_write(addr, val); break;
        case 7: prg32(val & 0x0F); mirror((val & 0x10) ? MIRROR_ONE_B : MIRROR_ONE_A); break;   // AxROM
        case 11: prg32(val & 3); chr_n(0, 8, val >> 4); break;              // Color Dreams
        case 13: chr_n(4, 4, val & 3); break;                               // CPROM
        case 34: if (N.chr_writable) prg32(val); break;                     // BNROM
        case 66: prg32((val >> 4) & 3); chr_n(0, 8, val & 3); break;        // GxROM
        case 71:                                                            // Camerica
            if (addr >= 0xC000) prg16(0, val);
            else if (addr >= 0x9000 && addr < 0xA000) mirror((val & 0x10) ? MIRROR_ONE_B : MIRROR_ONE_A);
            break;
        case 94: prg16(0, val >> 2); break;                                 // UN1ROM
        case 180: prg16(1, val); break;
    }
}

// Boards with registers below 0x8000
void nes_mapper_write_low(uint16_t addr, uint8_t val) {
    switch (N.mapper) {
        case 34:                                                            // NINA-001
            if (N.chr_writable || addr < 0x7FFD) return;
            nes_ppu_split();
            if (addr == 0x7FFD) prg32(val & 1);
            else chr_n(addr == 0x7FFE ? 0 : 4, 4, val & 0x0F);
            break;
        case 87:
            if (addr >= 0x6000) { nes_ppu_split(); chr_n(0, 8, (uint32_t)((val & 1) << 1 | ((val >> 1) & 1))); }
            break;
        case 140:
            if (addr >= 0x6000) { nes_ppu_split(); prg32((val >> 4) & 3); chr_n(0, 8, val & 0x0F); }
            break;
    }
}

void nes_mapper_reset(void) {
    for (int i = 0; i < 16; i++) N.reg[i] = 0;
    N.irq_count = N.irq_latch = 0;
    N.irq_reload = N.irq_enabled = false;
    N.wram = N.wram_mem;
    N.wram_writable = true;
    mirror(N.vertical ? MIRROR_VERTICAL : MIRROR_HORIZONTAL);
    prg16(0, 0);
    prg16(1, -1);
    chr_n(0, 8, 0);
    switch (N.mapper) {
        case 1: N.reg[0] = 0x0C; N.reg[4] = 0x10; mmc1_update(); break;
        case 4: case 206:
            N.reg[1] = 2; N.reg[2] = 4; N.reg[3] = 5; N.reg[4] = 6; N.reg[5] = 7; N.reg[7] = 1;
            mmc3_update();
            break;
        case 7: case 11: case 34: case 66: case 140: prg32(0); if (N.mapper == 7) mirror(MIRROR_ONE_A); break;
        case 87: N.wram = NULL; break;
    }
}
