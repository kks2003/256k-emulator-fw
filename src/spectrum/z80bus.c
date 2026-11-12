#include "z80bus.h"

// Read page for unmapped memory: the open Z80 data bus reads 0xFF
const uint8_t z80bus_open_page[Z80BUS_PAGE_SIZE] = {
    [0 ... Z80BUS_PAGE_SIZE - 1] = 0xFF
};
