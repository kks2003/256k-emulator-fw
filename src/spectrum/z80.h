#ifndef Z80_H
#define Z80_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Z80 Flag bits
#define FLAG_C  0x01
#define FLAG_N  0x02
#define FLAG_PV 0x04
#define FLAG_3  0x08
#define FLAG_H  0x10
#define FLAG_5  0x20
#define FLAG_Z  0x40
#define FLAG_S  0x80

typedef struct z80_s z80_t;

typedef uint8_t (*z80_read_fn)(z80_t *cpu, uint16_t addr);
typedef void    (*z80_write_fn)(z80_t *cpu, uint16_t addr, uint8_t val);
typedef uint8_t (*z80_in_fn)(z80_t *cpu, uint16_t port);
typedef void    (*z80_out_fn)(z80_t *cpu, uint16_t port, uint8_t val);

struct z80_s {
    // Main register set
    union { struct { uint8_t f, a; }; uint16_t af; };
    union { struct { uint8_t c, b; }; uint16_t bc; };
    union { struct { uint8_t e, d; }; uint16_t de; };
    union { struct { uint8_t l, h; }; uint16_t hl; };

    // Alternate register set
    union { struct { uint8_t f_prime, a_prime; }; uint16_t af_prime; };
    union { struct { uint8_t c_prime, b_prime; }; uint16_t bc_prime; };
    union { struct { uint8_t e_prime, d_prime; }; uint16_t de_prime; };
    union { struct { uint8_t l_prime, h_prime; }; uint16_t hl_prime; };

    // Index registers
    union { struct { uint8_t ixl, ixh; }; uint16_t ix; };
    union { struct { uint8_t iyl, iyh; }; uint16_t iy; };

    uint16_t sp;
    uint16_t pc;
    uint8_t  i;
    uint8_t  r;
    uint8_t  r7;

    bool iff1;
    bool iff2;
    uint8_t im;
    bool halted;

    // Interrupt requests
    bool irq_pending;
    uint8_t irq_vector;
    bool nmi_pending;

    // Cycle accounting
    uint32_t cycles;

    // Bus callbacks
    z80_read_fn  mem_read;
    z80_write_fn mem_write;
    z80_in_fn    io_read;
    z80_out_fn   io_write;
    void        *userdata;
};

void z80_init(z80_t *cpu);
void z80_reset(z80_t *cpu);
int  z80_step(z80_t *cpu);
void z80_request_irq(z80_t *cpu, uint8_t vector);
void z80_request_nmi(z80_t *cpu);

#ifdef __cplusplus
}
#endif

#endif // Z80_H
