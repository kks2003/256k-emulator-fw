#ifndef EMU_MEM_H
#define EMU_MEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Memory shared by the emulators (only one machine runs at a time)
// -----------------------------------------------------------------------------

// Machine RAM in SRAM: the emulated computer's ROM + RAM (64 kB address space).
// Every machine re-initializes it when it is started.
#define EMU_MACHINE_RAM_SIZE 0x10000u
uint8_t *emu_machine_ram(void);

// The card's 8 MB PSRAM, read and written through the cached XIP window.
//   0 MB .. 6 MB   Game Boy cartridge ROM
//   6 MB .. 7 MB   tape image of the current machine (Primo .ptp, TRS-80 .cas)
//   7 MB .. 8 MB   Game Boy cartridge RAM
#define EMU_PSRAM_GB_ROM       0x000000u
#define EMU_PSRAM_GB_ROM_MAX   (6u << 20)
#define EMU_PSRAM_TAPE         (6u << 20)
#define EMU_PSRAM_TAPE_MAX     (1u << 20)
#define EMU_PSRAM_GB_CART_RAM  (7u << 20)
#define EMU_PSRAM_GB_CART_MAX  (128u << 10)

bool emu_psram_init(void);   // once at boot, on Core 0, after the clock is set
bool emu_psram_ok(void);
uint8_t *emu_psram(uint32_t offset); // NULL if there is no PSRAM

#endif // EMU_MEM_H
