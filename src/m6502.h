#ifndef M6502_H
#define M6502_H

// 6502 core shared by the NES (2A03) and the Atari 2600 (6507). Its state is
// at the start of the machine RAM, at a constant address: the state of the
// machine begins with M6502_STATE.

#include <stdbool.h>
#include <stdint.h>
#include "emu_mem.h"

#define M6502_STATE \
    uint32_t cyc;                       /* bus cycles since the reset (wraps) */ \
    uint16_t pc; \
    uint8_t a, x, y, s; \
    uint8_t c, v, d, i;                 /* flags, 0 / 1 */ \
    uint8_t n, z;                       /* N = bit 7 of n, Z = (z == 0) */ \
    uint8_t i_poll;                     /* I flag as the interrupt logic sees it */ \
    bool nmi_pending, nmi_delay, jammed; \
    bool bcd;                           /* decimal mode works (not on the NES) */ \
    uint8_t bus;                        /* last value on the data bus */ \
    /* direct access, everything else goes to the handlers: */ \
    uint32_t rom_from;                  /* from here on: prg[], read only */ \
    uint32_t ram_to;                    /* below this: ram[], 2 kB, mirrored */ \
    uint8_t (*io_read)(uint16_t a); \
    void (*io_write)(uint16_t a, uint8_t v); \
    const uint8_t *prg[4];              /* 8 kB pages at 0x8000 */ \
    uint8_t ram[0x800];

typedef struct { M6502_STATE } m6502_t;

void m6502_step(void);                          // one instruction
void m6502_interrupt(uint16_t vector, uint8_t b);
uint8_t m6502_read(uint16_t a);                 // one bus cycle

#endif // M6502_H
