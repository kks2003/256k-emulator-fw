#ifndef __Z80USER_INCLUDED__
#define __Z80USER_INCLUDED__

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// The z80emu "context" is a z80_bus_t (first member of the machine state),
// see z80bus.h. Memory goes through 1 kB page tables, I/O through callbacks.
#include "z80bus.h"

#define Z80_BUS ((z80_bus_t *)context)

#define Z80_READ_BYTE(address, x) \
    do { \
        (x) = z80bus_read(Z80_BUS, (uint16_t)(address)); \
    } while (0)

#define Z80_FETCH_BYTE(address, x) Z80_READ_BYTE((address), (x))

#define Z80_READ_WORD(address, x) \
    do { \
        uint16_t a = (uint16_t)(address); \
        (x) = (uint16_t)(z80bus_read(Z80_BUS, a) | (z80bus_read(Z80_BUS, (uint16_t)(a + 1)) << 8)); \
    } while (0)

#define Z80_FETCH_WORD(address, x) Z80_READ_WORD((address), (x))

#define Z80_WRITE_BYTE(address, x) \
    do { \
        z80bus_write(Z80_BUS, (uint16_t)(address), (uint8_t)(x)); \
    } while (0)

#define Z80_WRITE_WORD(address, x) \
    do { \
        uint16_t a = (uint16_t)(address); \
        z80bus_write(Z80_BUS, a, (uint8_t)(x)); \
        z80bus_write(Z80_BUS, (uint16_t)(a + 1), (uint8_t)((x) >> 8)); \
    } while (0)

#define Z80_READ_WORD_INTERRUPT(address, x) Z80_READ_WORD((address), (x))
#define Z80_WRITE_WORD_INTERRUPT(address, x) Z80_WRITE_WORD((address), (x))

// Note: uses z80emu's local elapsed_cycles (in scope at every IN instruction)
#define Z80_INPUT_BYTE(port, x) \
    do { \
        Z80_BUS->in_cycles = elapsed_cycles; \
        (x) = Z80_BUS->in(Z80_BUS, (uint16_t)(port)); \
    } while (0)

#define Z80_OUTPUT_BYTE(port, x, cycles) \
    do { \
        Z80_BUS->out(Z80_BUS, (uint16_t)(port), (uint8_t)(x), (int)(cycles)); \
    } while (0)

#ifdef __cplusplus
}
#endif

#endif // __Z80USER_INCLUDED__
