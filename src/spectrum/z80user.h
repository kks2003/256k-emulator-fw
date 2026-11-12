#ifndef __Z80USER_INCLUDED__
#define __Z80USER_INCLUDED__

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct spectrum_s;
typedef struct spectrum_s spectrum_t;

uint8_t spec_in_byte(spectrum_t *spec, uint16_t port);
void spec_out_byte(spectrum_t *spec, uint16_t port, uint8_t val, int cycles);

// Memory: 64KB RAM/ROM
#define Z80_READ_BYTE(address, x) \
    do { \
        (x) = *(const uint8_t *)(((uintptr_t)context) + ((address) & 0xFFFF)); \
    } while (0)

#define Z80_FETCH_BYTE(address, x) Z80_READ_BYTE((address), (x))

#define Z80_READ_WORD(address, x) \
    do { \
        const uint8_t *mem = (const uint8_t *)context; \
        uint16_t a = (uint16_t)((address) & 0xFFFF); \
        (x) = (uint16_t)(mem[a] | (mem[(uint16_t)(a + 1)] << 8)); \
    } while (0)

#define Z80_FETCH_WORD(address, x) Z80_READ_WORD((address), (x))

#define Z80_WRITE_BYTE(address, x) \
    do { \
        uint16_t a = (uint16_t)((address) & 0xFFFF); \
        if (a >= 0x4000) { \
            ((uint8_t *)context)[a] = (uint8_t)(x); \
        } \
    } while (0)

#define Z80_WRITE_WORD(address, x) \
    do { \
        uint16_t a = (uint16_t)((address) & 0xFFFF); \
        if (a >= 0x4000) { \
            uint8_t *mem = (uint8_t *)context; \
            mem[a] = (uint8_t)(x); \
            if (a < 0xFFFF) mem[a + 1] = (uint8_t)((x) >> 8); \
        } \
    } while (0)

#define Z80_READ_WORD_INTERRUPT(address, x) Z80_READ_WORD((address), (x))
#define Z80_WRITE_WORD_INTERRUPT(address, x) Z80_WRITE_WORD((address), (x))

#define Z80_INPUT_BYTE(port, x) \
    do { \
        (x) = spec_in_byte((spectrum_t *)context, (uint16_t)(port)); \
    } while (0)

#define Z80_OUTPUT_BYTE(port, x, cycles) \
    do { \
        spec_out_byte((spectrum_t *)context, (uint16_t)(port), (uint8_t)(x), (int)(cycles)); \
    } while (0)

#ifdef __cplusplus
}
#endif

#endif // __Z80USER_INCLUDED__
