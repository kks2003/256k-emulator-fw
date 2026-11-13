#ifndef Z80BUS_H
#define Z80BUS_H

// -----------------------------------------------------------------------------
// Generic Z80 machine bus for z80emu: every Z80-based machine (ZX Spectrum,
// Primo, HT-1080Z, ...) puts a z80_bus_t as the FIRST member of its state
// struct and passes that struct as the z80emu "context".
//
// Memory is mapped in 1 kB pages: rd[] for reads, wr[] for writes. A NULL
// write page ignores writes (ROM / unmapped). Unmapped reads should point at
// z80bus_open_page (0xFF bytes).
// -----------------------------------------------------------------------------

#include <stdint.h>
#include <stddef.h>

#define Z80BUS_PAGE_SHIFT 10
#define Z80BUS_PAGE_SIZE  (1u << Z80BUS_PAGE_SHIFT)
#define Z80BUS_PAGE_MASK  (Z80BUS_PAGE_SIZE - 1u)
#define Z80BUS_PAGES      (65536u >> Z80BUS_PAGE_SHIFT)

typedef struct z80_bus_s z80_bus_t;

struct z80_bus_s {
    const uint8_t *rd[Z80BUS_PAGES];
    uint8_t *wr[Z80BUS_PAGES];
    uint8_t (*in)(z80_bus_t *bus, uint16_t port);
    // T-states elapsed in the current z80emu run at the time of an IN
    // (set by the CPU core just before in() is called)
    int in_cycles;
    // cycles: T-states elapsed in the current z80emu run (for audio timing)
    void (*out)(z80_bus_t *bus, uint16_t port, uint8_t val, int cycles);
    // Optional: called for writes to pages without a write mapping (ROM),
    // e.g. MSX cartridge bank switching. NULL: such writes are ignored.
    void (*rom_write)(z80_bus_t *bus, uint16_t addr, uint8_t val);
};

extern const uint8_t z80bus_open_page[Z80BUS_PAGE_SIZE];

// Map [addr, addr + size) (both multiples of 1 kB). rd / wr may be NULL:
// NULL rd reads 0xFF, NULL wr ignores writes.
static inline void z80bus_map(z80_bus_t *bus, uint32_t addr, uint32_t size,
                              const uint8_t *rd, uint8_t *wr) {
    for (uint32_t off = 0; off < size; off += Z80BUS_PAGE_SIZE) {
        uint32_t p = ((addr + off) >> Z80BUS_PAGE_SHIFT) & (Z80BUS_PAGES - 1);
        bus->rd[p] = rd ? rd + off : z80bus_open_page;
        bus->wr[p] = wr ? wr + off : NULL;
    }
}

static inline uint8_t z80bus_read(const z80_bus_t *bus, uint16_t a) {
    return bus->rd[a >> Z80BUS_PAGE_SHIFT][a & Z80BUS_PAGE_MASK];
}

static inline void z80bus_write(z80_bus_t *bus, uint16_t a, uint8_t v) {
    uint8_t *p = bus->wr[a >> Z80BUS_PAGE_SHIFT];
    if (p) p[a & Z80BUS_PAGE_MASK] = v;
    else if (bus->rom_write) bus->rom_write(bus, a, v);
}

#endif // Z80BUS_H
