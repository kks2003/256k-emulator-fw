// 6502 (2A03, no decimal mode) of the NES. Every access to the bus is one
// cycle, so the cycle count follows from the accesses themselves.

#include "nes_int.h"
#include "cartsave.h"

#define N (*nes)

// The interrupt lines are looked at before the last cycle of an instruction:
// they must have been there for this long (dots) to be served after it
#ifndef NMI_LEAD
#define NMI_LEAD 2
#endif
#ifndef IRQ_LEAD
#define IRQ_LEAD 3
#endif

static uint8_t __attribute__((noinline)) io_read(uint16_t a) {
    if (a < 0x4000) {
        nes_events();
        return N.bus = nes_ppu_read(a);
    }
    if (a >= 0x6000) return N.wram ? (N.bus = N.wram[a & 0x1FFF]) : N.bus;
    if (a == 0x4015) {
        nes_events();
        return nes_apu_read_status();   // (does not drive the external bus)
    }
    if (a == 0x4016 || a == 0x4017) {
        int p = a & 1;
        if (N.strobe) N.shift[p] = N.pad[p];
        uint8_t r = (uint8_t)((N.bus & 0xE0) | (N.shift[p] & 1));
        N.shift[p] = (uint8_t)((N.shift[p] >> 1) | 0x80);
        return N.bus = r;
    }
    return N.bus;
}

// Kept out of line: the RAM is needed elsewhere, and there is time enough
#define SMALL static __attribute__((noinline))

SMALL uint8_t rd(uint16_t a) {
    N.cyc++;
    if (a >= 0x8000) return N.bus = N.prg[(a >> 13) & 3][a & 0x1FFF];
    if (a < 0x2000) return N.bus = N.ram[a & 0x7FF];
    return io_read(a);
}

static void oam_dma(uint8_t page) {
    N.cyc += 1 + (N.cyc & 1);
    uint16_t a = (uint16_t)(page << 8);
    if (page < 0x20 || page >= 0x60) {
        const uint8_t *src = page < 0x20 ? &N.ram[a & 0x7FF]
                           : page >= 0x80 ? &N.prg[(a >> 13) & 3][a & 0x1FFF]
                           : N.wram ? &N.wram[a & 0x1FFF] : NULL;
        nes_events();
        for (int i = 0; i < 256; i++) {
            uint8_t v = src ? src[i] : N.bus;
            uint8_t o = N.oam_addr++;
            N.oam[o] = ((o & 3) == 2) ? (v & 0xE3) : v;
        }
        N.cyc += 512;
    } else {
        for (int i = 0; i < 256; i++) {
            uint8_t v = rd((uint16_t)(a + i));
            N.cyc++;
            nes_ppu_write(0x2004, v);
        }
    }
}

static void __attribute__((noinline)) io_write(uint16_t a, uint8_t v) {
    if (a < 0x4000) {
        nes_events();
        nes_ppu_write(a, v);
    } else if (a >= 0x8000) {
        nes_events();
        nes_mapper_write(a, v);
        nes_schedule();
    } else if (a >= 0x6000) {
        if (N.wram && N.wram_writable) {
            N.wram[a & 0x1FFF] = v;
            cartsave_nes.touched = true;
        }
        nes_mapper_write_low(a, v);
    } else if (a == 0x4014) {
        oam_dma(v);
    } else if (a == 0x4016) {
        N.strobe = v & 1;
        if (N.strobe) { N.shift[0] = N.pad[0]; N.shift[1] = N.pad[1]; }
    } else if (a < 0x4018) {
        nes_events();
        nes_apu_write(a, v);
        nes_schedule();
    }
}

SMALL void wr(uint16_t a, uint8_t v) {
    N.cyc++;
    N.bus = v;
    if (a < 0x2000) N.ram[a & 0x7FF] = v;
    else io_write(a, v);
}

static inline void tick(void) { N.cyc++; }
static inline uint8_t fetch(void) {
    uint16_t a = N.pc++;
    if (a < 0x8000) return rd(a);
    N.cyc++;                            // (the bus value is only noted in m_abs)
    return N.prg[(a >> 13) & 3][a & 0x1FFF];
}
static inline void push(uint8_t v) { N.cyc++; N.ram[0x100 | N.s--] = v; }
static inline uint8_t pull(void) { N.cyc++; return N.ram[0x100 | ++N.s]; }
static inline uint8_t zrd(uint8_t a) { N.cyc++; return N.ram[a]; }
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
    unsigned r = N.a + m + N.c;
    N.v = ((N.a ^ r) & (m ^ r) & 0x80) != 0;
    N.c = r > 0xFF;
    nz(N.a = (uint8_t)r);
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
static inline uint8_t isb(uint8_t m) { adc((uint8_t)~++m); return m; }

SMALL void branch(bool take) {
    int8_t d = (int8_t)fetch();
    if (!take) return;
    tick();
    uint16_t t = (uint16_t)(N.pc + d);
    if ((t ^ N.pc) & 0xFF00) tick();
    N.pc = t;
}

static void interrupt(uint16_t vector, uint8_t b) {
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

static void __attribute__((optimize("O2"))) step(void) {
    uint8_t old_i = N.i;
    uint8_t op = fetch();
    switch (op) {
        ALU(0x00, nz(N.a |= m))
        ALU(0x20, nz(N.a &= m))
        ALU(0x40, nz(N.a ^= m))
        ALU(0x60, adc(m))
        ALU(0xA0, nz(N.a = m))
        ALU(0xC0, cmp(N.a, m))
        ALU(0xE0, adc((uint8_t)~m))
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
        case 0x00: fetch(); interrupt(0xFFFE, 1); break;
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
        case 0xEB: adc((uint8_t)~fetch()); break;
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

void nes_schedule(void) {
    // the PPU counts in dots, 3 per cycle
    int32_t d = (int32_t)(N.ppu_event_dot - N.cyc * 3u);
    uint32_t t = N.cyc + (uint32_t)(d > 0 ? (d + 2) / 3 : 0);
    if ((int32_t)(N.apu_event - t) < 0) t = N.apu_event;
    N.next_event = t;
}

void nes_events(void) {
    while ((int32_t)(N.cyc - N.next_event) >= 0) {
        if ((int32_t)(N.cyc - N.apu_event) >= 0) nes_apu_run();
        if ((int32_t)(N.cyc * 3u - N.ppu_event_dot) >= 0) nes_ppu_run();
        nes_schedule();
    }
}

void nes_cpu_reset(void) {
    N.s = (uint8_t)(N.s - 3);
    N.i = N.i_poll = 1;
    N.z = 1;
    N.jammed = false;
    N.nmi_pending = N.nmi_delay = false;
    uint16_t l = N.prg[3][0x1FFC];
    N.pc = (uint16_t)(l | N.prg[3][0x1FFD] << 8);
    N.cyc += 7;
}

void nes_cpu_run_frame(void) {
    N.frame_done = false;
    while (!N.frame_done) {
        if ((int32_t)(N.cyc - N.next_event) >= 0) {
            nes_events();
            continue;
        }
        if (N.jammed) { N.cyc = N.next_event; continue; }
        if (N.nmi_delay) {
            N.nmi_delay = false;            // NMI switched on in the vertical blank: one instruction later
            N.nmi_pending = true;
            N.nmi_dot = N.cyc * 3u;
        } else if (N.nmi_pending && (int32_t)(N.cyc * 3u - N.nmi_dot) >= NMI_LEAD) {
            N.nmi_pending = false;
            tick(); tick();
            interrupt(0xFFFA, 0);
            continue;
        } else if (N.irq && !N.i_poll && (int32_t)(N.cyc * 3u - N.irq_dot) >= IRQ_LEAD) {
            tick(); tick();
            interrupt(0xFFFE, 0);
            continue;
        }
        step();
    }
}
