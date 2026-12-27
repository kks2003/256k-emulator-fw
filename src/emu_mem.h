#ifndef EMU_MEM_H
#define EMU_MEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Memory shared by the emulators (only one machine runs at a time)
// -----------------------------------------------------------------------------

// Machine RAM in SRAM: the emulated computer's RAM (and ROM copy). 128 kB:
// enough for the Spectrum 128K. Every machine re-initializes it when it is
// started and claims it, so a machine can tell whether its state survived.
#define EMU_MACHINE_RAM_SIZE 0x20000u
extern uint8_t emu_machine_ram_mem[];   // the same with a fixed address (faster in hot loops)
uint8_t *emu_machine_ram(void);

enum { EMU_OWNER_NONE = 0, EMU_OWNER_SPECTRUM, EMU_OWNER_GAMEBOY, EMU_OWNER_PRIMO, EMU_OWNER_HT1080Z,
       EMU_OWNER_SG1000, EMU_OWNER_COLECO, EMU_OWNER_MSX, EMU_OWNER_SMS, EMU_OWNER_JUPACE, EMU_OWNER_CPC, EMU_OWNER_NES, EMU_OWNER_A2600, EMU_OWNER_ZX81,
       EMU_OWNER_DISK };
void emu_machine_ram_claim(int owner);
int emu_machine_ram_owner(void);

// The card's 8 MB PSRAM, read and written through the cached XIP window.
//   0 MB .. 5 MB   Game Boy or NES cartridge ROM; in disk mode the disks A: and B: (1 MB each)
//   5 MB .. 6 MB   system ROMs of the current machine (e.g. Amstrad CPC)
//   6 MB .. 6.5 MB tape image of the current machine (Primo .ptp, TRS-80 .cas)
//   6.5 MB .. 7 MB file load area (snapshots, programs read from the pendrive)
//   7 MB .. +128 kB  Game Boy cartridge RAM
//   7.25 MB .. 7.5 MB  file list of the USB Commander
#define EMU_PSRAM_GB_ROM       0x000000u
#define EMU_PSRAM_GB_ROM_MAX   (5u << 20)
#define EMU_PSRAM_SYSROM       (5u << 20)
#define EMU_PSRAM_SYSROM_MAX   (1u << 20)
#define EMU_PSRAM_TAPE         (6u << 20)
#define EMU_PSRAM_TAPE_MAX     (512u << 10)
#define EMU_PSRAM_FILE         ((6u << 20) + (512u << 10))
#define EMU_PSRAM_FILE_MAX     (512u << 10)
#define EMU_PSRAM_GB_CART_RAM  (7u << 20)
#define EMU_PSRAM_GB_CART_MAX  (128u << 10)
#define EMU_PSRAM_DIR          ((7u << 20) + (256u << 10))
#define EMU_PSRAM_DIR_MAX      (256u << 10)

bool emu_psram_init(void);   // once at boot, on Core 0, after the clock is set
bool emu_psram_ok(void);
uint8_t *emu_psram(uint32_t offset); // NULL if there is no PSRAM

#endif // EMU_MEM_H
