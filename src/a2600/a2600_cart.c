// Cartridge boards of the Atari 2600

#include "a2600_int.h"
#include <string.h>

#define C (*a26)

enum { T_PLAIN, T_F8, T_F6, T_F4, T_FA, T_E0, T_E7, T_3F, T_3E, T_FE, T_EF, T_F0, T_DPC, T_CV };

static bool has_code(const uint8_t *sig, size_t len, int times) {
    for (uint32_t i = 0; i + len <= C.rom_size; i++) {
        if (memcmp(C.rom + i, sig, len) == 0 && --times == 0) return true;
    }
    return false;
}
#define CODE(times, ...) has_code((const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__}), times)

static bool is_3f(void) { return CODE(2, 0x85, 0x3F); }
static bool is_3e(void) { return CODE(1, 0x85, 0x3E, 0xA9, 0x00); }
static bool is_e0(void) {
    return CODE(1, 0x8D, 0xE0, 0x1F) || CODE(1, 0x8D, 0xE0, 0x5F) || CODE(1, 0x8D, 0xE9, 0xFF) || CODE(1, 0x0C, 0xE0, 0x1F) ||
           CODE(1, 0xAD, 0xE0, 0x1F) || CODE(1, 0xAD, 0xE9, 0xFF) || CODE(1, 0xAD, 0xED, 0xFF) || CODE(1, 0xAD, 0xF3, 0xBF);
}
static bool is_e7(void) {
    return CODE(1, 0xAD, 0xE2, 0xFF) || CODE(1, 0xAD, 0xE5, 0xFF) || CODE(1, 0xAD, 0xE5, 0x1F) || CODE(1, 0xAD, 0xE7, 0x1F) ||
           CODE(1, 0x0C, 0xE7, 0x1F) || CODE(1, 0x8D, 0xE7, 0xFF) || CODE(1, 0x8D, 0xE7, 0x1F);
}
static bool is_fe(void) {
    return CODE(1, 0x20, 0x00, 0xD0, 0xC6, 0xC5) || CODE(1, 0x20, 0xC3, 0xF8, 0xA5, 0x82) ||
           CODE(1, 0xD0, 0xFB, 0x20, 0x73, 0xFE) || CODE(1, 0x20, 0x00, 0xF0, 0x84, 0xD6);
}
static bool is_f0(void) { return CODE(1, 0xAD, 0xF0, 0xFF) || CODE(1, 0x0C, 0xF0, 0xFF) || CODE(1, 0x2C, 0xF0, 0xFF) || CODE(1, 0x8D, 0xF0, 0xFF); }

// Superchip: 128 bytes of RAM in front of every bank; the file has the same
// bytes at the write and the read addresses there
static bool has_superchip(void) {
    for (uint32_t b = 0; b < C.rom_size; b += 0x1000) {
        if (memcmp(C.rom + b, C.rom + b + 128, 128) != 0) return false;
    }
    return true;
}

static void bank4k(int bank) {
    const uint8_t *p = C.rom + ((uint32_t)bank * 0x1000u) % C.rom_size;
    C.bank = (uint8_t)bank;
    for (int i = 0; i < 4; i++) C.slice[i] = p + i * 0x400;
}
static void bank2k_low(int bank) {
    const uint8_t *p = C.rom + ((uint32_t)bank * 0x800u) % C.rom_size;
    C.slice[0] = p;
    C.slice[1] = p + 0x400;
}
static void top2k(void) {
    C.slice[2] = C.rom + C.rom_size - 0x800;
    C.slice[3] = C.rom + C.rom_size - 0x400;
}

const char *cart_setup(void) {
    uint32_t n = C.rom_size;
    C.cart_ram_wr = NULL;
    if (n <= 0x800 && (CODE(1, 0x9D, 0xFF, 0xF3) || CODE(1, 0x99, 0x00, 0xF4))) {
        memmove(C.rom + 0x800, C.rom, 0x800);   // CommaVid: 1 kB RAM below the 2 kB ROM
        C.rom_size = 0x1000;
        C.cart_type = T_CV;
        return NULL;
    }
    if (n < 0x1000) {                           // 2 kB and the small home-made ones: repeated
        uint32_t unit = 0x80;
        while (unit < n) unit *= 2;
        for (uint32_t i = unit; i < 0x1000; i++) C.rom[i] = C.rom[i % unit];
        C.rom_size = 0x1000;
        C.cart_type = T_PLAIN;
        return NULL;
    }
    if (n == 0x1000) C.cart_type = T_PLAIN;
    else if (n == 0x2000) C.cart_type = is_e0() ? T_E0 : is_3e() ? T_3E : is_3f() ? T_3F : is_fe() ? T_FE : T_F8;
    else if (n >= 0x2800 && n <= 0x2900) C.cart_type = T_DPC;
    else if (n == 0x3000) C.cart_type = T_FA;
    else if (n == 0x4000) C.cart_type = is_e7() ? T_E7 : is_3e() ? T_3E : T_F6;
    else if (n == 0x8000 && CODE(2, 'D', 'P', 'C', '+')) return "ARM-os (DPC+) cartridge, nem megy";
    else if (n == 0x8000) C.cart_type = is_3e() ? T_3E : is_3f() ? T_3F : T_F4;
    else if (n == 0x10000) C.cart_type = is_3e() ? T_3E : is_3f() ? T_3F : is_f0() ? T_F0 : T_EF;
    else return "Ismeretlen cartridge-méret";
    switch (C.cart_type) {
        case T_F8: case T_F6: case T_F4: case T_EF: if (has_superchip()) C.cart_ram_wr = C.cart_ram; break;
        case T_FA: C.cart_ram_wr = C.cart_ram; break;
    }
    return NULL;
}

void cart_reset(void) {
    C.bank2 = 0;
    C.fe_armed = false;
    memset(&C.dpc, 0, sizeof(C.dpc));
    C.dpc.rng = 1;
    C.dpc.cyc = C.cyc;
    C.plain_middle = C.cart_type != T_E7 && C.cart_type != T_3E && C.cart_type != T_CV && C.cart_type != T_FE;
    switch (C.cart_type) {
        case T_E0: for (int i = 0; i < 4; i++) C.slice[i] = C.rom + (4 + i) * 0x400; break;
        case T_E7: C.bank = 0; bank2k_low(0); top2k(); break;
        case T_3F: case T_3E: C.bank = 0; bank2k_low(0); top2k(); break;
        case T_F8: case T_DPC: bank4k(1); break;
        case T_FA: bank4k(2); break;
        case T_F6: bank4k(0); break;
        case T_F4: bank4k(7); break;
        default: bank4k(0); break;
    }
}

// Addresses that switch banks, on reading and on writing
static void hotspots(uint16_t a) {
    a &= 0xFFF;
    switch (C.cart_type) {
        case T_F8: case T_DPC: if (a == 0xFF8 || a == 0xFF9) bank4k(a - 0xFF8); break;
        case T_F6: if (a >= 0xFF6 && a <= 0xFF9) bank4k(a - 0xFF6); break;
        case T_F4: if (a >= 0xFF4 && a <= 0xFFB) bank4k(a - 0xFF4); break;
        case T_FA: if (a >= 0xFF8 && a <= 0xFFA) bank4k(a - 0xFF8); break;
        case T_EF: if (a >= 0xFE0 && a <= 0xFEF) bank4k(a - 0xFE0); break;
        case T_F0: if (a == 0xFF0) bank4k((C.bank + 1) & 15); break;
        case T_E0:
            if (a >= 0xFE0 && a <= 0xFF7) C.slice[(a - 0xFE0) >> 3] = C.rom + (a & 7) * 0x400;
            break;
        case T_E7:
            if (a >= 0xFE0 && a <= 0xFE7) { C.bank = a & 7; bank2k_low(C.bank); }
            else if (a >= 0xFE8 && a <= 0xFEB) C.bank2 = a & 3;
            break;
    }
}

// --- DPC (Pitfall II): graphics fetchers, random numbers, three voices ------------------
static void dpc_music_clock(void) {
    // the voices run from an oscillator of about 20 kHz
    uint32_t d = C.cyc - C.dpc.cyc;
    C.dpc.cyc = C.cyc;
    C.dpc.frac += d * 1100;
    uint32_t n = C.dpc.frac / 65536;
    C.dpc.frac %= 65536;
    for (int i = 5; i < 8; i++) {
        if (!C.dpc.music[i]) continue;
        uint32_t top = C.dpc.top[i] + 1u, low = C.dpc.counter[i] & 0xFF;
        if (low >= top) low = top - 1;
        low = (low + top - n % top) % top;
        if (low <= C.dpc.bottom[i]) C.dpc.flag[i] = 0;
        else C.dpc.flag[i] = 0xFF;
        C.dpc.counter[i] = (uint16_t)((C.dpc.counter[i] & 0x700) | low);
    }
}

static uint8_t dpc_read(uint16_t a) {
    int i = a & 7, f = (a >> 3) & 7;
    uint8_t r = 0;
    if (f == 0) ;                               // these do not touch the fetchers
    else if (C.dpc.music[i]) dpc_music_clock();
    else if ((C.dpc.counter[i] & 0xFF) == C.dpc.top[i]) C.dpc.flag[i] = 0xFF;
    else if ((C.dpc.counter[i] & 0xFF) == C.dpc.bottom[i]) C.dpc.flag[i] = 0;
    uint8_t data = C.rom[0x2000 + 2047 - C.dpc.counter[i]];
    switch (f) {
        case 0:
            if (i < 4) {
                uint8_t x = C.dpc.rng;
                C.dpc.rng = (uint8_t)(x << 1 | (~(x >> 7 ^ x >> 5 ^ x >> 4 ^ x >> 3) & 1));
                r = C.dpc.rng;
            } else {
                static const uint8_t mix[8] = { 0, 4, 5, 9, 6, 10, 11, 15 };
                dpc_music_clock();
                r = mix[(C.dpc.music[5] && C.dpc.flag[5] ? 1 : 0) | (C.dpc.music[6] && C.dpc.flag[6] ? 2 : 0) |
                        (C.dpc.music[7] && C.dpc.flag[7] ? 4 : 0)];
            }
            break;
        case 1: r = data; break;
        case 2: r = data & C.dpc.flag[i]; break;
        case 3: r = (uint8_t)(data << 4 | data >> 4) & C.dpc.flag[i]; break;
        case 4: for (int b = 0; b < 8; b++) if (data >> b & 1) r |= (uint8_t)(0x80 >> b);
                r &= C.dpc.flag[i];
                break;
        case 5: r = (uint8_t)(data >> 1) & C.dpc.flag[i]; break;
        case 6: r = (uint8_t)(data << 1) & C.dpc.flag[i]; break;
        case 7: r = C.dpc.flag[i]; break;
    }
    if (f && !C.dpc.music[i]) C.dpc.counter[i] = (C.dpc.counter[i] - 1) & 0x7FF;
    return r;
}

static void dpc_write(uint16_t a, uint8_t v) {
    int i = a & 7;
    switch ((a >> 3) & 7) {
        case 0: C.dpc.top[i] = v; C.dpc.flag[i] = 0; break;
        case 1: C.dpc.bottom[i] = v; break;
        case 2: C.dpc.counter[i] = (uint16_t)((C.dpc.counter[i] & 0x700) | (C.dpc.music[i] ? C.dpc.top[i] : v)); break;
        case 3:
            C.dpc.counter[i] = (uint16_t)((v & 7) << 8 | (C.dpc.counter[i] & 0xFF));
            if (i >= 5) C.dpc.music[i] = v & 0x10;
            break;
        case 6: C.dpc.rng = 1; break;
    }
}

// --- the processor's side -----------------------------------------------------------
uint8_t cart_read(uint16_t addr) {
    uint16_t a = addr & 0xFFF;
    if (C.cart_type == T_PLAIN) return C.rom[a];
    if (C.cart_type == T_CV && a < 0x800) return a < 0x400 ? C.cart_ram[a] : (C.cart_ram[a - 0x400] = C.bus);
    if (a < 0x200 && C.cart_ram_wr && C.cart_type != T_3E) {
        uint16_t n = C.cart_type == T_FA ? 0x100 : 0x80;
        if (a < n) return C.cart_ram[a] = C.bus;        // reading the write address spoils it
        if (a < 2 * n) return C.cart_ram[a - n];
    } else if (C.cart_type == T_DPC && a < 0x80) {
        if (a < 0x40) return dpc_read(a);
        dpc_write(a, C.bus);
        return C.bus;
    } else if (C.cart_type == T_3E && a < 0x800 && C.cart_ram_wr) {
        if (a < 0x400) return C.cart_ram_wr[a];
    } else if (C.cart_type == T_E7) {
        if (a < 0x800 && C.bank == 7) {
            if (a >= 0x400) return C.cart_ram[a - 0x400];
            return C.cart_ram[a] = C.bus;
        }
        if (a >= 0x800 && a < 0xA00) {
            uint8_t *r = C.cart_ram + 0x400 + C.bank2 * 0x100;
            if (a >= 0x900) return r[a - 0x900];
            return r[a - 0x800] = C.bus;
        }
    }
    hotspots(a);
    return C.slice[a >> 10][a & 0x3FF];
}

void cart_write(uint16_t addr, uint8_t val) {
    uint16_t a = addr & 0xFFF;
    if (C.cart_type == T_CV) { if (a >= 0x400 && a < 0x800) C.cart_ram[a - 0x400] = val; return; }
    if (a < 0x200 && C.cart_ram_wr && C.cart_type != T_3E) {
        if (a < (C.cart_type == T_FA ? 0x100 : 0x80)) { C.cart_ram[a] = val; return; }
    } else if (C.cart_type == T_DPC && a >= 0x40 && a < 0x80) {
        dpc_write(a, val);
        return;
    } else if (C.cart_type == T_3E && C.cart_ram_wr && a >= 0x400 && a < 0x800) {
        C.cart_ram_wr[a - 0x400] = val;
        return;
    } else if (C.cart_type == T_E7) {
        if (a < 0x400 && C.bank == 7) { C.cart_ram[a] = val; return; }
        if (a >= 0x800 && a < 0x900) { C.cart_ram[0x400 + C.bank2 * 0x100 + (a - 0x800)] = val; return; }
    }
    hotspots(a);
}

void cart_bus(uint16_t addr) {                  // (C.bus: the value written)
    uint16_t a = addr & 0x1FFF;
    if (C.cart_type == T_3F && a <= 0x3F) bank2k_low(C.bus);
    if (C.cart_type == T_3E) {
        if (a == 0x3F) { C.cart_ram_wr = NULL; bank2k_low(C.bus); }
        if (a == 0x3E) C.cart_ram_wr = C.cart_ram + (C.bus & 31) * 0x400u;
    }
}

// Activision FE: the data byte right after an access to 0x1FE (the stack during
// JSR and RTS: the high byte of the address) selects the bank with its bit 5
void cart_fe(uint16_t addr) {
    if (C.cart_type != T_FE) return;
    if (C.fe_armed) bank4k(C.bus & 0x20 ? 0 : 1);
    C.fe_armed = (addr & 0x1FFF) == 0x1FE;
}
