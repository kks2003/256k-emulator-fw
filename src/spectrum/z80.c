#include "z80.h"
#include <string.h>

void z80_init(z80_t *cpu) {
    memset(cpu, 0, sizeof(*cpu));
    z80_reset(cpu);
}

void z80_reset(z80_t *cpu) {
    cpu->pc = 0x0000;
    cpu->sp = 0xFFFF;
    cpu->af = 0xFFFF;
    cpu->bc = 0xFFFF;
    cpu->de = 0xFFFF;
    cpu->hl = 0xFFFF;
    cpu->ix = 0xFFFF;
    cpu->iy = 0xFFFF;
    cpu->af_prime = 0xFFFF;
    cpu->bc_prime = 0xFFFF;
    cpu->de_prime = 0xFFFF;
    cpu->hl_prime = 0xFFFF;
    cpu->i = 0;
    cpu->r = 0;
    cpu->r7 = 0;
    cpu->iff1 = false;
    cpu->iff2 = false;
    cpu->im = 0;
    cpu->halted = false;
    cpu->irq_pending = false;
    cpu->nmi_pending = false;
    cpu->cycles = 0;
}

void z80_request_irq(z80_t *cpu, uint8_t vector) {
    cpu->irq_pending = true;
    cpu->irq_vector = vector;
}

void z80_request_nmi(z80_t *cpu) {
    cpu->nmi_pending = true;
}

static inline uint8_t rd(z80_t *cpu, uint16_t addr) {
    return cpu->mem_read(cpu, addr);
}

static inline void wr(z80_t *cpu, uint16_t addr, uint8_t val) {
    cpu->mem_write(cpu, addr, val);
}

static inline uint8_t fetch(z80_t *cpu) {
    uint8_t val = rd(cpu, cpu->pc++);
    cpu->r = (cpu->r & 0x80) | ((cpu->r + 1) & 0x7F);
    return val;
}

static inline uint16_t fetch16(z80_t *cpu) {
    uint8_t l = fetch(cpu);
    uint8_t h = fetch(cpu);
    return (uint16_t)(l | (h << 8));
}

static inline void push16(z80_t *cpu, uint16_t val) {
    cpu->sp -= 2;
    wr(cpu, cpu->sp, val & 0xFF);
    wr(cpu, cpu->sp + 1, val >> 8);
}

static inline uint16_t pop16(z80_t *cpu) {
    uint8_t l = rd(cpu, cpu->sp);
    uint8_t h = rd(cpu, cpu->sp + 1);
    cpu->sp += 2;
    return (uint16_t)(l | (h << 8));
}

static inline uint8_t alu_add(z80_t *cpu, uint8_t a, uint8_t b, bool carry) {
    int c = carry ? 1 : 0;
    int res = a + b + c;
    uint8_t r = (uint8_t)res;
    int h = (a & 0x0F) + (b & 0x0F) + c;
    int v = (~(a ^ b) & (a ^ r) & 0x80);

    cpu->f = (r & 0x80 ? FLAG_S : 0) |
             (r == 0 ? FLAG_Z : 0) |
             (h > 0x0F ? FLAG_H : 0) |
             (v ? FLAG_PV : 0) |
             (res > 0xFF ? FLAG_C : 0);
    return r;
}

static inline uint8_t alu_sub(z80_t *cpu, uint8_t a, uint8_t b, bool carry) {
    int c = carry ? 1 : 0;
    int res = a - b - c;
    uint8_t r = (uint8_t)res;
    int h = (a & 0x0F) - (b & 0x0F) - c;
    int v = ((a ^ b) & (a ^ r) & 0x80);

    cpu->f = FLAG_N |
             (r & 0x80 ? FLAG_S : 0) |
             (r == 0 ? FLAG_Z : 0) |
             (h < 0 ? FLAG_H : 0) |
             (v ? FLAG_PV : 0) |
             (res < 0 ? FLAG_C : 0);
    return r;
}

static inline uint8_t parity(uint8_t val) {
    val ^= val >> 4;
    val ^= val >> 2;
    val ^= val >> 1;
    return (~val) & 1;
}

static inline uint8_t alu_and(z80_t *cpu, uint8_t a, uint8_t b) {
    uint8_t r = a & b;
    cpu->f = FLAG_H | (r & 0x80 ? FLAG_S : 0) | (r == 0 ? FLAG_Z : 0) | (parity(r) ? FLAG_PV : 0);
    return r;
}

static inline uint8_t alu_xor(z80_t *cpu, uint8_t a, uint8_t b) {
    uint8_t r = a ^ b;
    cpu->f = (r & 0x80 ? FLAG_S : 0) | (r == 0 ? FLAG_Z : 0) | (parity(r) ? FLAG_PV : 0);
    return r;
}

static inline uint8_t alu_or(z80_t *cpu, uint8_t a, uint8_t b) {
    uint8_t r = a | b;
    cpu->f = (r & 0x80 ? FLAG_S : 0) | (r == 0 ? FLAG_Z : 0) | (parity(r) ? FLAG_PV : 0);
    return r;
}

static inline uint8_t alu_inc(z80_t *cpu, uint8_t a) {
    uint8_t r = a + 1;
    cpu->f = (cpu->f & FLAG_C) |
             (r & 0x80 ? FLAG_S : 0) |
             (r == 0 ? FLAG_Z : 0) |
             ((a & 0x0F) == 0x0F ? FLAG_H : 0) |
             (a == 0x7F ? FLAG_PV : 0);
    return r;
}

static inline uint8_t alu_dec(z80_t *cpu, uint8_t a) {
    uint8_t r = a - 1;
    cpu->f = (cpu->f & FLAG_C) | FLAG_N |
             (r & 0x80 ? FLAG_S : 0) |
             (r == 0 ? FLAG_Z : 0) |
             ((a & 0x0F) == 0 ? FLAG_H : 0) |
             (a == 0x80 ? FLAG_PV : 0);
    return r;
}

int z80_step(z80_t *cpu) {
    // 1. Check NMI
    if (cpu->nmi_pending) {
        cpu->nmi_pending = false;
        cpu->iff2 = cpu->iff1;
        cpu->iff1 = false;
        push16(cpu, cpu->pc);
        cpu->pc = 0x0066;
        cpu->halted = false;
        return 11;
    }

    // 2. Check maskable IRQ
    if (cpu->irq_pending && cpu->iff1) {
        cpu->irq_pending = false;
        cpu->iff1 = false;
        cpu->iff2 = false;
        cpu->halted = false;
        push16(cpu, cpu->pc);
        if (cpu->im == 1 || cpu->im == 0) {
            cpu->pc = 0x0038;
            return 13;
        } else if (cpu->im == 2) {
            uint16_t vec_addr = (uint16_t)((cpu->i << 8) | cpu->irq_vector);
            uint8_t l = rd(cpu, vec_addr);
            uint8_t h = rd(cpu, vec_addr + 1);
            cpu->pc = (uint16_t)(l | (h << 8));
            return 19;
        }
    }

    if (cpu->halted) {
        return 4;
    }

    uint8_t op = fetch(cpu);
    switch (op) {
        case 0x00: return 4; // NOP
        case 0x76: cpu->halted = true; return 4; // HALT
        case 0xF3: cpu->iff1 = false; cpu->iff2 = false; return 4; // DI
        case 0xFB: cpu->iff1 = true; cpu->iff2 = true; return 4;   // EI

        // 8-bit Loads
        case 0x3E: cpu->a = fetch(cpu); return 7; // LD A, n
        case 0x06: cpu->b = fetch(cpu); return 7; // LD B, n
        case 0x0E: cpu->c = fetch(cpu); return 7; // LD C, n
        case 0x16: cpu->d = fetch(cpu); return 7; // LD D, n
        case 0x1E: cpu->e = fetch(cpu); return 7; // LD E, n
        case 0x26: cpu->h = fetch(cpu); return 7; // LD H, n
        case 0x2E: cpu->l = fetch(cpu); return 7; // LD L, n

        // 16-bit Loads
        case 0x01: cpu->bc = fetch16(cpu); return 10; // LD BC, nn
        case 0x11: cpu->de = fetch16(cpu); return 10; // LD DE, nn
        case 0x21: cpu->hl = fetch16(cpu); return 10; // LD HL, nn
        case 0x31: cpu->sp = fetch16(cpu); return 10; // LD SP, nn

        // Jump, Call, Ret
        case 0xC3: cpu->pc = fetch16(cpu); return 10; // JP nn
        case 0x18: { int8_t rel = (int8_t)fetch(cpu); cpu->pc += rel; return 12; } // JR d
        case 0x20: { int8_t rel = (int8_t)fetch(cpu); if (!(cpu->f & FLAG_Z)) { cpu->pc += rel; return 12; } return 7; } // JR NZ, d
        case 0x28: { int8_t rel = (int8_t)fetch(cpu); if (cpu->f & FLAG_Z) { cpu->pc += rel; return 12; } return 7; }   // JR Z, d
        case 0x30: { int8_t rel = (int8_t)fetch(cpu); if (!(cpu->f & FLAG_C)) { cpu->pc += rel; return 12; } return 7; } // JR NC, d
        case 0x38: { int8_t rel = (int8_t)fetch(cpu); if (cpu->f & FLAG_C) { cpu->pc += rel; return 12; } return 7; }   // JR C, d

        case 0xCD: { uint16_t target = fetch16(cpu); push16(cpu, cpu->pc); cpu->pc = target; return 17; } // CALL nn
        case 0xC9: cpu->pc = pop16(cpu); return 10; // RET

        // Stack
        case 0xC5: push16(cpu, cpu->bc); return 11; // PUSH BC
        case 0xD5: push16(cpu, cpu->de); return 11; // PUSH DE
        case 0xE5: push16(cpu, cpu->hl); return 11; // PUSH HL
        case 0xF5: push16(cpu, cpu->af); return 11; // PUSH AF

        case 0xC1: cpu->bc = pop16(cpu); return 10; // POP BC
        case 0xD1: cpu->de = pop16(cpu); return 10; // POP DE
        case 0xE1: cpu->hl = pop16(cpu); return 10; // POP HL
        case 0xF1: cpu->af = pop16(cpu); return 10; // POP AF

        // I/O
        case 0xD3: { uint8_t p = fetch(cpu); cpu->io_write(cpu, (uint16_t)((cpu->a << 8) | p), cpu->a); return 11; } // OUT (n), A
        case 0xDB: { uint8_t p = fetch(cpu); cpu->a = cpu->io_read(cpu, (uint16_t)((cpu->a << 8) | p)); return 11; } // IN A, (n)

        // ALU A, r
        case 0x80: cpu->a = alu_add(cpu, cpu->a, cpu->b, false); return 4;
        case 0x81: cpu->a = alu_add(cpu, cpu->a, cpu->c, false); return 4;
        case 0x82: cpu->a = alu_add(cpu, cpu->a, cpu->d, false); return 4;
        case 0x83: cpu->a = alu_add(cpu, cpu->a, cpu->e, false); return 4;
        case 0x84: cpu->a = alu_add(cpu, cpu->a, cpu->h, false); return 4;
        case 0x85: cpu->a = alu_add(cpu, cpu->a, cpu->l, false); return 4;
        case 0x87: cpu->a = alu_add(cpu, cpu->a, cpu->a, false); return 4;

        case 0x90: cpu->a = alu_sub(cpu, cpu->a, cpu->b, false); return 4;
        case 0x91: cpu->a = alu_sub(cpu, cpu->a, cpu->c, false); return 4;
        case 0x92: cpu->a = alu_sub(cpu, cpu->a, cpu->d, false); return 4;
        case 0x93: cpu->a = alu_sub(cpu, cpu->a, cpu->e, false); return 4;
        case 0x94: cpu->a = alu_sub(cpu, cpu->a, cpu->h, false); return 4;
        case 0x95: cpu->a = alu_sub(cpu, cpu->a, cpu->l, false); return 4;
        case 0x97: cpu->a = alu_sub(cpu, cpu->a, cpu->a, false); return 4;

        case 0xA0: cpu->a = alu_and(cpu, cpu->a, cpu->b); return 4;
        case 0xA1: cpu->a = alu_and(cpu, cpu->a, cpu->c); return 4;
        case 0xA2: cpu->a = alu_and(cpu, cpu->a, cpu->d); return 4;
        case 0xA3: cpu->a = alu_and(cpu, cpu->a, cpu->e); return 4;
        case 0xA4: cpu->a = alu_and(cpu, cpu->a, cpu->h); return 4;
        case 0xA5: cpu->a = alu_and(cpu, cpu->a, cpu->l); return 4;
        case 0xA7: cpu->a = alu_and(cpu, cpu->a, cpu->a); return 4;

        case 0xAF: cpu->a = alu_xor(cpu, cpu->a, cpu->a); return 4; // XOR A

        case 0xB0: cpu->a = alu_or(cpu, cpu->a, cpu->b); return 4;
        case 0xB1: cpu->a = alu_or(cpu, cpu->a, cpu->c); return 4;
        case 0xB2: cpu->a = alu_or(cpu, cpu->a, cpu->d); return 4;
        case 0xB3: cpu->a = alu_or(cpu, cpu->a, cpu->e); return 4;
        case 0xB4: cpu->a = alu_or(cpu, cpu->a, cpu->h); return 4;
        case 0xB5: cpu->a = alu_or(cpu, cpu->a, cpu->l); return 4;
        case 0xB7: cpu->a = alu_or(cpu, cpu->a, cpu->a); return 4;

        case 0xB8: alu_sub(cpu, cpu->a, cpu->b, false); return 4; // CP B
        case 0xB9: alu_sub(cpu, cpu->a, cpu->c, false); return 4; // CP C
        case 0xBA: alu_sub(cpu, cpu->a, cpu->d, false); return 4; // CP D
        case 0xBB: alu_sub(cpu, cpu->a, cpu->e, false); return 4; // CP E
        case 0xBC: alu_sub(cpu, cpu->a, cpu->h, false); return 4; // CP H
        case 0xBD: alu_sub(cpu, cpu->a, cpu->l, false); return 4; // CP L
        case 0xBF: alu_sub(cpu, cpu->a, cpu->a, false); return 4; // CP A
        case 0xFE: alu_sub(cpu, cpu->a, fetch(cpu), false); return 7; // CP n

        // INC / DEC r
        case 0x04: cpu->b = alu_inc(cpu, cpu->b); return 4;
        case 0x0C: cpu->c = alu_inc(cpu, cpu->c); return 4;
        case 0x14: cpu->d = alu_inc(cpu, cpu->d); return 4;
        case 0x1C: cpu->e = alu_inc(cpu, cpu->e); return 4;
        case 0x24: cpu->h = alu_inc(cpu, cpu->h); return 4;
        case 0x2C: cpu->l = alu_inc(cpu, cpu->l); return 4;
        case 0x3C: cpu->a = alu_inc(cpu, cpu->a); return 4;

        case 0x05: cpu->b = alu_dec(cpu, cpu->b); return 4;
        case 0x0D: cpu->c = alu_dec(cpu, cpu->c); return 4;
        case 0x15: cpu->d = alu_dec(cpu, cpu->d); return 4;
        case 0x1D: cpu->e = alu_dec(cpu, cpu->e); return 4;
        case 0x25: cpu->h = alu_dec(cpu, cpu->h); return 4;
        case 0x2D: cpu->l = alu_dec(cpu, cpu->l); return 4;
        case 0x3D: cpu->a = alu_dec(cpu, cpu->a); return 4;

        // INC / DEC 16-bit
        case 0x03: cpu->bc++; return 6;
        case 0x13: cpu->de++; return 6;
        case 0x23: cpu->hl++; return 6;
        case 0x33: cpu->sp++; return 6;

        case 0x0B: cpu->bc--; return 6;
        case 0x1B: cpu->de--; return 6;
        case 0x2B: cpu->hl--; return 6;
        case 0x3B: cpu->sp--; return 6;

        // Exchange
        case 0xEB: { uint16_t tmp = cpu->de; cpu->de = cpu->hl; cpu->hl = tmp; return 4; } // EX DE, HL
        case 0x08: { uint16_t tmp = cpu->af; cpu->af = cpu->af_prime; cpu->af_prime = tmp; return 4; } // EX AF, AF'
        case 0xD9: {
            uint16_t tmp;
            tmp = cpu->bc; cpu->bc = cpu->bc_prime; cpu->bc_prime = tmp;
            tmp = cpu->de; cpu->de = cpu->de_prime; cpu->de_prime = tmp;
            tmp = cpu->hl; cpu->hl = cpu->hl_prime; cpu->hl_prime = tmp;
            return 4;
        } // EXX

        // Memory load via HL / BC / DE
        case 0x77: wr(cpu, cpu->hl, cpu->a); return 7; // LD (HL), A
        case 0x7E: cpu->a = rd(cpu, cpu->hl); return 7; // LD A, (HL)
        case 0x02: wr(cpu, cpu->bc, cpu->a); return 7; // LD (BC), A
        case 0x12: wr(cpu, cpu->de, cpu->a); return 7; // LD (DE), A
        case 0x0A: cpu->a = rd(cpu, cpu->bc); return 7; // LD A, (BC)
        case 0x1A: cpu->a = rd(cpu, cpu->de); return 7; // LD A, (DE)

        case 0x32: { uint16_t a = fetch16(cpu); wr(cpu, a, cpu->a); return 13; } // LD (nn), A
        case 0x3A: { uint16_t a = fetch16(cpu); cpu->a = rd(cpu, a); return 13; } // LD A, (nn)

        // Extended opcodes ED prefix
        case 0xED: {
            uint8_t op2 = fetch(cpu);
            switch (op2) {
                case 0x47: cpu->i = cpu->a; return 9; // LD I, A
                case 0x4F: cpu->r = cpu->a; cpu->r7 = cpu->a & 0x80; return 9; // LD R, A
                case 0x57: cpu->a = cpu->i; cpu->f = (cpu->f & FLAG_C) | (cpu->a & 0x80 ? FLAG_S : 0) | (cpu->a == 0 ? FLAG_Z : 0) | (cpu->iff2 ? FLAG_PV : 0); return 9; // LD A, I
                case 0x5F: cpu->a = (cpu->r & 0x7F) | cpu->r7; cpu->f = (cpu->f & FLAG_C) | (cpu->a & 0x80 ? FLAG_S : 0) | (cpu->a == 0 ? FLAG_Z : 0) | (cpu->iff2 ? FLAG_PV : 0); return 9; // LD A, R
                case 0x56: cpu->im = 1; return 8; // IM 1
                case 0x5E: cpu->im = 2; return 8; // IM 2
                case 0x46: cpu->im = 0; return 8; // IM 0
                case 0xB0: { // LDIR
                    wr(cpu, cpu->de++, rd(cpu, cpu->hl++));
                    cpu->bc--;
                    cpu->f &= ~(FLAG_N | FLAG_H | FLAG_PV);
                    if (cpu->bc != 0) {
                        cpu->pc -= 2;
                        cpu->f |= FLAG_PV;
                        return 21;
                    }
                    return 16;
                }
                case 0xB8: { // LDDR
                    wr(cpu, cpu->de--, rd(cpu, cpu->hl--));
                    cpu->bc--;
                    cpu->f &= ~(FLAG_N | FLAG_H | FLAG_PV);
                    if (cpu->bc != 0) {
                        cpu->pc -= 2;
                        cpu->f |= FLAG_PV;
                        return 21;
                    }
                    return 16;
                }
                default: return 8;
            }
        }

        default:
            return 4;
    }
}
