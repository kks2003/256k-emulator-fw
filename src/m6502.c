// NMOS 6502: the 6507 of the Atari 2600 and the 2A03 of the NES (which has no
// decimal mode). Every access to the bus is one cycle, so
// the cycle count follows from the accesses themselves.

#include "m6502.h"

#define N (*(m6502_t *)(void *)emu_machine_ram_mem)

// Kept out of line: the RAM is needed elsewhere, and there is time enough
#define SMALL static __attribute__((noinline))

SMALL uint8_t rd(uint16_t a) {
    N.cyc++;
    if (a >= N.rom_from) return N.bus = N.prg[(a >> 13) & 3][a & 0x1FFF];
    if (a < N.ram_to) return N.bus = N.ram[a & 0x7FF];
    return N.io_read(a);
}

SMALL void wr(uint16_t a, uint8_t v) {
    N.cyc++;
    N.bus = v;
    if (a < N.ram_to) N.ram[a & 0x7FF] = v;
    else N.io_write(a, v);
}

static inline void tick(void) { N.cyc++; }
static inline uint8_t fetch(void) {
    uint16_t a = N.pc++;
    if (a < N.rom_from) return rd(a);
    N.cyc++;                            // (the bus value is only noted in m_abs)
    return N.prg[(a >> 13) & 3][a & 0x1FFF];
}
SMALL void push(uint8_t v) {
    uint16_t a = 0x100 | N.s--;
    if (!N.ram_to) { wr(a, v); return; }
    N.cyc++;
    N.ram[a] = v;
}
SMALL uint8_t pull(void) {
    uint16_t a = 0x100 | ++N.s;
    if (!N.ram_to) return rd(a);
    N.cyc++;
    return N.ram[a];
}
static inline uint8_t zrd(uint8_t a) { return rd(a); }
static inline void nz(uint8_t v) { N.n = N.z = v; }

static uint8_t get_p(uint8_t b) {
    return (uint8_t)((N.n & 0x80) | N.v << 6 | 0x20 | b << 4 | N.d << 3 | N.i << 2 | (N.z == 0) << 1 | N.c);
}
static void set_p(uint8_t p) {
    N.n = p & 0x80;
    N.v = (p >> 6) & 1;
    N.d = (p >> 3) & 1;
    N.i = (p >> 2) & 1;
    N.z = !(p & 2);
    N.c = p & 1;
}

// --- addressing modes ---
static inline uint16_t m_zp(void) { return fetch(); }
SMALL uint16_t m_zpi(uint8_t i) { uint8_t z = fetch(); tick(); return (uint8_t)(z + i); }
SMALL uint16_t m_abs(void) { uint16_t l = fetch(); N.bus = fetch(); return (uint16_t)(l | N.bus << 8); }
SMALL uint16_t index_read(uint16_t base, uint8_t i) {
    uint16_t a = (uint16_t)(base + i);
    if ((a ^ base) & 0xFF00) rd((uint16_t)((base & 0xFF00) | (a & 0xFF)));
    return a;
}
SMALL uint16_t index_write(uint16_t base, uint8_t i) {
    uint16_t a = (uint16_t)(base + i);
    rd((uint16_t)((base & 0xFF00) | (a & 0xFF)));
    return a;
}
SMALL uint16_t m_ix(void) {
    uint8_t z = fetch(); tick(); z = (uint8_t)(z + N.x);
    uint16_t l = zrd(z);
    return (uint16_t)(l | zrd((uint8_t)(z + 1)) << 8);
}
SMALL uint16_t m_iy(void) {
    uint8_t z = fetch();
    uint16_t l = zrd(z);
    return (uint16_t)(l | zrd((uint8_t)(z + 1)) << 8);
}

// --- operations ---
SMALL void adc(uint8_t m) {
    if (N.d && N.bcd) {
        unsigned lo = (N.a & 15u) + (m & 15u) + N.c, hi = (N.a >> 4) + (m >> 4);
        N.z = (uint8_t)(N.a + m + N.c);
        if (lo > 9) { lo += 6; hi++; }
        N.n = (uint8_t)(hi << 4);
        N.v = (((N.a ^ (hi << 4)) & ~(N.a ^ m)) & 0x80) != 0;
        if (hi > 9) hi += 6;
        N.c = hi > 15;
        N.a = (uint8_t)(hi << 4 | (lo & 15));
        return;
    }
    unsigned r = N.a + m + N.c;
    N.v = ((N.a ^ r) & (m ^ r) & 0x80) != 0;
    N.c = r > 0xFF;
    nz(N.a = (uint8_t)r);
}
SMALL void sbc(uint8_t m) {
    unsigned old = N.a, borrow = !N.c;
    bool dec = N.d && N.bcd;
    if (dec) N.d = 0;
    adc((uint8_t)~m);                   // the flags are the binary ones
    if (dec) {
        N.d = 1;
        int lo = (int)(old & 15) - (m & 15) - (int)borrow, hi = (int)(old >> 4) - (m >> 4);
        if (lo < 0) { lo -= 6; hi--; }
        if (hi < 0) hi -= 6;
        N.a = (uint8_t)((unsigned)hi << 4 | (lo & 15));
    }
}
static inline void cmp(uint8_t r, uint8_t m) { N.c = r >= m; nz((uint8_t)(r - m)); }
static inline void bit(uint8_t m) { N.z = N.a & m; N.n = m; N.v = (m >> 6) & 1; }
static inline uint8_t asl(uint8_t m) { N.c = m >> 7; nz(m = (uint8_t)(m << 1)); return m; }
static inline uint8_t lsr(uint8_t m) { N.c = m & 1; nz(m >>= 1); return m; }
static inline uint8_t rol(uint8_t m) { uint8_t c = N.c; N.c = m >> 7; nz(m = (uint8_t)(m << 1 | c)); return m; }
static inline uint8_t ror(uint8_t m) { uint8_t c = N.c; N.c = m & 1; nz(m = (uint8_t)(m >> 1 | c << 7)); return m; }
static inline uint8_t inc(uint8_t m) { nz(++m); return m; }
static inline uint8_t dec(uint8_t m) { nz(--m); return m; }
static inline uint8_t slo(uint8_t m) { m = asl(m); nz(N.a |= m); return m; }
static inline uint8_t rla(uint8_t m) { m = rol(m); nz(N.a &= m); return m; }
static inline uint8_t sre(uint8_t m) { m = lsr(m); nz(N.a ^= m); return m; }
static inline uint8_t rra(uint8_t m) { m = ror(m); adc(m); return m; }
static inline uint8_t dcp(uint8_t m) { cmp(N.a, --m); return m; }
static inline uint8_t isb(uint8_t m) { sbc(++m); return m; }

SMALL void branch(bool take) {
    int8_t d = (int8_t)fetch();
    if (!take) return;
    tick();
    uint16_t t = (uint16_t)(N.pc + d);
    if ((t ^ N.pc) & 0xFF00) tick();
    N.pc = t;
}

void m6502_interrupt(uint16_t vector, uint8_t b) {
    push((uint8_t)(N.pc >> 8));
    push((uint8_t)N.pc);
    push(get_p(b));
    if (N.nmi_pending && vector == 0xFFFE) { N.nmi_pending = false; vector = 0xFFFA; }
    N.i = N.i_poll = 1;
    uint16_t l = rd(vector);
    N.pc = (uint16_t)(l | rd((uint16_t)(vector + 1)) << 8);
}

static __attribute__((noinline)) void rmw(uint16_t e, uint8_t (*op)(uint8_t)) {
    uint8_t m = rd(e);
    wr(e, m);
    wr(e, op(m));
}
#define RMW(mode, op) rmw(mode, op); break
#define ALU(base, stmt) \
    case base + 0x09: { uint8_t m = fetch(); stmt; } break; \
    case base + 0x05: { uint8_t m = rd(m_zp()); stmt; } break; \
    case base + 0x15: { uint8_t m = rd(m_zpi(N.x)); stmt; } break; \
    case base + 0x0D: { uint8_t m = rd(m_abs()); stmt; } break; \
    case base + 0x1D: { uint8_t m = rd(index_read(m_abs(), N.x)); stmt; } break; \
    case base + 0x19: { uint8_t m = rd(index_read(m_abs(), N.y)); stmt; } break; \
    case base + 0x01: { uint8_t m = rd(m_ix()); stmt; } break; \
    case base + 0x11: { uint8_t m = rd(index_read(m_iy(), N.y)); stmt; } break;
#define SHIFT(base, op) \
    case base + 0x0A: tick(); N.a = op(N.a); break; \
    case base + 0x06: RMW(m_zp(), op); \
    case base + 0x16: RMW(m_zpi(N.x), op); \
    case base + 0x0E: RMW(m_abs(), op); \
    case base + 0x1E: RMW(index_write(m_abs(), N.x), op);
#define ILL(base, op) \
    case base + 0x07: RMW(m_zp(), op); \
    case base + 0x17: RMW(m_zpi(N.x), op); \
    case base + 0x0F: RMW(m_abs(), op); \
    case base + 0x1F: RMW(index_write(m_abs(), N.x), op); \
    case base + 0x1B: RMW(index_write(m_abs(), N.y), op); \
    case base + 0x03: RMW(m_ix(), op); \
    case base + 0x13: RMW(index_write(m_iy(), N.y), op);

// SHX / SHY: the high byte of the address takes part in the value
static void store_high(uint16_t base, uint8_t i, uint8_t v) {
    uint16_t a = index_write(base, i);
    v &= (uint8_t)((base >> 8) + 1);
    if ((a ^ base) & 0xFF00) a = (uint16_t)((a & 0xFF) | v << 8);
    wr(a, v);
}

uint8_t m6502_read(uint16_t a) { return rd(a); }

void __attribute__((optimize("O2"))) m6502_step(void) {
    uint8_t old_i = N.i;
    uint8_t op = fetch();
    switch (op) {
        ALU(0x00, nz(N.a |= m))
        ALU(0x20, nz(N.a &= m))
        ALU(0x40, nz(N.a ^= m))
        ALU(0x60, adc(m))
        ALU(0xA0, nz(N.a = m))
        ALU(0xC0, cmp(N.a, m))
        ALU(0xE0, sbc(m))
        SHIFT(0x00, asl)
        SHIFT(0x20, rol)
        SHIFT(0x40, lsr)
        SHIFT(0x60, ror)
        case 0xC6: RMW(m_zp(), dec);
        case 0xD6: RMW(m_zpi(N.x), dec);
        case 0xCE: RMW(m_abs(), dec);
        case 0xDE: RMW(index_write(m_abs(), N.x), dec);
        case 0xE6: RMW(m_zp(), inc);
        case 0xF6: RMW(m_zpi(N.x), inc);
        case 0xEE: RMW(m_abs(), inc);
        case 0xFE: RMW(index_write(m_abs(), N.x), inc);

        case 0x85: wr(m_zp(), N.a); break;
        case 0x95: wr(m_zpi(N.x), N.a); break;
        case 0x8D: wr(m_abs(), N.a); break;
        case 0x9D: wr(index_write(m_abs(), N.x), N.a); break;
        case 0x99: wr(index_write(m_abs(), N.y), N.a); break;
        case 0x81: wr(m_ix(), N.a); break;
        case 0x91: wr(index_write(m_iy(), N.y), N.a); break;
        case 0x86: wr(m_zp(), N.x); break;
        case 0x96: wr(m_zpi(N.y), N.x); break;
        case 0x8E: wr(m_abs(), N.x); break;
        case 0x84: wr(m_zp(), N.y); break;
        case 0x94: wr(m_zpi(N.x), N.y); break;
        case 0x8C: wr(m_abs(), N.y); break;

        case 0xA2: nz(N.x = fetch()); break;
        case 0xA6: nz(N.x = rd(m_zp())); break;
        case 0xB6: nz(N.x = rd(m_zpi(N.y))); break;
        case 0xAE: nz(N.x = rd(m_abs())); break;
        case 0xBE: nz(N.x = rd(index_read(m_abs(), N.y))); break;
        case 0xA0: nz(N.y = fetch()); break;
        case 0xA4: nz(N.y = rd(m_zp())); break;
        case 0xB4: nz(N.y = rd(m_zpi(N.x))); break;
        case 0xAC: nz(N.y = rd(m_abs())); break;
        case 0xBC: nz(N.y = rd(index_read(m_abs(), N.x))); break;

        case 0xE0: cmp(N.x, fetch()); break;
        case 0xE4: cmp(N.x, rd(m_zp())); break;
        case 0xEC: cmp(N.x, rd(m_abs())); break;
        case 0xC0: cmp(N.y, fetch()); break;
        case 0xC4: cmp(N.y, rd(m_zp())); break;
        case 0xCC: cmp(N.y, rd(m_abs())); break;
        case 0x24: bit(rd(m_zp())); break;
        case 0x2C: bit(rd(m_abs())); break;

        case 0xAA: tick(); nz(N.x = N.a); break;
        case 0xA8: tick(); nz(N.y = N.a); break;
        case 0x8A: tick(); nz(N.a = N.x); break;
        case 0x98: tick(); nz(N.a = N.y); break;
        case 0xBA: tick(); nz(N.x = N.s); break;
        case 0x9A: tick(); N.s = N.x; break;
        case 0xE8: tick(); nz(++N.x); break;
        case 0xC8: tick(); nz(++N.y); break;
        case 0xCA: tick(); nz(--N.x); break;
        case 0x88: tick(); nz(--N.y); break;

        case 0x18: tick(); N.c = 0; break;
        case 0x38: tick(); N.c = 1; break;
        case 0xB8: tick(); N.v = 0; break;
        case 0xD8: tick(); N.d = 0; break;
        case 0xF8: tick(); N.d = 1; break;
        // the interrupt logic sees these one instruction later
        case 0x58: tick(); N.i = 0; N.i_poll = old_i; return;
        case 0x78: tick(); N.i = 1; N.i_poll = old_i; return;
        case 0x28: tick(); tick(); set_p(pull()); N.i_poll = old_i; return;

        case 0x10: branch(!(N.n & 0x80)); break;
        case 0x30: branch(N.n & 0x80); break;
        case 0x50: branch(!N.v); break;
        case 0x70: branch(N.v); break;
        case 0x90: branch(!N.c); break;
        case 0xB0: branch(N.c); break;
        case 0xD0: branch(N.z != 0); break;
        case 0xF0: branch(N.z == 0); break;

        case 0x4C: N.pc = m_abs(); break;
        case 0x6C: {
            uint16_t p = m_abs(), l = rd(p);
            N.pc = (uint16_t)(l | rd((uint16_t)((p & 0xFF00) | ((p + 1) & 0xFF))) << 8);
            break;
        }
        case 0x20: {
            uint16_t l = fetch();
            tick();
            push((uint8_t)(N.pc >> 8));
            push((uint8_t)N.pc);
            N.pc = (uint16_t)(l | rd(N.pc) << 8);
            break;
        }
        case 0x60: { tick(); tick(); uint16_t l = pull(); N.pc = (uint16_t)(l | pull() << 8); tick(); N.pc++; break; }
        case 0x40: { tick(); tick(); set_p(pull()); uint16_t l = pull(); N.pc = (uint16_t)(l | pull() << 8); break; }
        case 0x00: fetch(); m6502_interrupt(0xFFFE, 1); break;
        case 0x48: tick(); push(N.a); break;
        case 0x08: tick(); push(get_p(1)); break;
        case 0x68: tick(); tick(); nz(N.a = pull()); break;

        // --- undocumented instructions (a few games use them) ---
        ILL(0x00, slo)
        ILL(0x20, rla)
        ILL(0x40, sre)
        ILL(0x60, rra)
        ILL(0xC0, dcp)
        ILL(0xE0, isb)
        case 0xA7: nz(N.a = N.x = rd(m_zp())); break;
        case 0xB7: nz(N.a = N.x = rd(m_zpi(N.y))); break;
        case 0xAF: nz(N.a = N.x = rd(m_abs())); break;
        case 0xBF: nz(N.a = N.x = rd(index_read(m_abs(), N.y))); break;
        case 0xA3: nz(N.a = N.x = rd(m_ix())); break;
        case 0xB3: nz(N.a = N.x = rd(index_read(m_iy(), N.y))); break;
        case 0xAB: nz(N.a = N.x = fetch()); break;
        case 0x87: wr(m_zp(), N.a & N.x); break;
        case 0x97: wr(m_zpi(N.y), N.a & N.x); break;
        case 0x8F: wr(m_abs(), N.a & N.x); break;
        case 0x83: wr(m_ix(), N.a & N.x); break;
        case 0x0B: case 0x2B: nz(N.a &= fetch()); N.c = N.a >> 7; break;
        case 0x4B: N.a &= fetch(); N.a = lsr(N.a); break;
        case 0x6B: {
            N.a &= fetch();
            nz(N.a = (uint8_t)(N.a >> 1 | N.c << 7));
            N.c = (N.a >> 6) & 1;
            N.v = ((N.a >> 6) ^ (N.a >> 5)) & 1;
            break;
        }
        case 0xCB: { uint8_t m = fetch(), t = N.a & N.x; N.c = t >= m; nz(N.x = (uint8_t)(t - m)); break; }
        case 0xEB: sbc(fetch()); break;
        case 0x9C: { uint16_t b = m_abs(); store_high(b, N.x, N.y); break; }
        case 0x9E: { uint16_t b = m_abs(); store_high(b, N.y, N.x); break; }
        case 0x9F: { uint16_t b = m_abs(); store_high(b, N.y, N.a & N.x); break; }
        case 0x93: { uint16_t b = m_iy(); store_high(b, N.y, N.a & N.x); break; }
        case 0x9B: { uint16_t b = m_abs(); N.s = N.a & N.x; store_high(b, N.y, N.s); break; }
        case 0xBB: nz(N.a = N.x = N.s = rd(index_read(m_abs(), N.y)) & N.s); break;
        case 0x8B: nz(N.a = (N.a | 0xEE) & N.x & fetch()); break;

        case 0x1A: case 0x3A: case 0x5A: case 0x7A: case 0xDA: case 0xEA: case 0xFA: tick(); break;
        case 0x80: case 0x82: case 0x89: case 0xC2: case 0xE2: fetch(); break;
        case 0x04: case 0x44: case 0x64: rd(m_zp()); break;
        case 0x14: case 0x34: case 0x54: case 0x74: case 0xD4: case 0xF4: rd(m_zpi(N.x)); break;
        case 0x0C: rd(m_abs()); break;
        case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: case 0xFC: rd(index_read(m_abs(), N.x)); break;
        default: N.pc--; N.jammed = true; break;     // the processor stops here
    }
    N.i_poll = N.i;
}

