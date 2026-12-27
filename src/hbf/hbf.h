#ifndef HBF_H
#define HBF_H

// -----------------------------------------------------------------------------
// The Videoton HBF floppy disk card, played for the TVC by this card
// -----------------------------------------------------------------------------
// Not an emulated machine: the TVC itself runs the disk ROM (VT-DOS or UPM) and
// the card answers like the HBF does (tvcdoc: upm.md 5., MAME bus/tvc/hbf.cpp):
//   $C000-$CFFF  one 4 kB page of the 16 kB disk ROM     $D000-$DFFF  4 kB RAM
//   I/O x0-x3    WD1793   x4 W: drive, side, motor  R: DRQ (bit 7), INTRQ (bit 0)
//   I/O x8 W     ROM page (bits 5-4)
// and one register of our own, for the DOS modules (see hbf_boot.asm):
//   I/O x9 W     window: 0 disk ROM/RAM, 1-2 half of the module, $F0 leave,
//                $E1 Commander: until x12 reads 0, x10/x11 W are the keyboard rows
//          R     1: start the DOS module
// The disks are .DSK images (raw sectors) in PSRAM; disk_mode.c writes the changed
// sectors back to the pendrive.
//
// hbf_mem_* and hbf_io_* are called from the TVC bus interrupt on Core 1 and use
// SRAM only; hbf_poll() on Core 0 copies the sectors from and to the PSRAM.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HBF_ROM_SIZE   0x4000u
#define HBF_RAM_SIZE   0x1000u
#define HBF_DRIVES     2
#define HBF_IMAGE_MAX  (1u << 20)

typedef struct {
    uint8_t *image;             // NULL: no disk
    bool writable;
    uint8_t cylinders, heads, sectors;
    uint8_t head_pos;           // physical position of an 80 track drive
} hbf_drive_t;

typedef struct {
    uint8_t *rom;               // 16 kB, SRAM
    uint8_t *ram;               // 4 kB, SRAM
    const uint8_t *module;      // 16 kB, SRAM; NULL: only BASIC
    volatile uint32_t rom_page; // offset in rom
    volatile uint8_t bank;      // register x9
    volatile bool leave;        // the TVC goes back to the menu
    volatile bool pause;        // the TVC waits while the Commander is open
    uint8_t key_row;
    volatile uint8_t *keys;     // 16 rows, for the Commander
    const uint8_t *volatile low;    // $C000-$CFFF and
    const uint8_t *volatile high;   // $D000-$DFFF as the TVC reads them
    hbf_drive_t drive[HBF_DRIVES];
    // WD1793
    volatile uint8_t command, status, track, sector, data;
    volatile uint8_t param;     // register x4
    volatile bool drq, intrq, type1;
    uint16_t pos, len;
    // Core 1 asks for a sector (wanted, request), Core 0 copies it and answers with
    // the number of the request (served, last); all other registers are Core 1's
    volatile bool wanted, found;
    volatile uint32_t request, served;
    // The other way: Core 1 has filled the buffer (store), Core 0 has copied it (stored)
    volatile uint32_t store, stored, store_lba;
    volatile uint8_t store_drive;
    enum { HBF_IDLE = 0, HBF_NEXT_SECTOR, HBF_END, HBF_TRACK } volatile after_store;
    // Write track (formatting)
    uint16_t track_pos;
    uint8_t mark, id[4], id_pos;        // mark: FE = reading an ID, FB = the data
    uint8_t buffer[512];
} hbf_t;

extern hbf_t hbf;

// rom (16 kB), ram (4 kB) and module (16 kB or NULL) stay in use until the next call
void hbf_init(uint8_t *rom, uint8_t *ram, const uint8_t *module);
void hbf_reset(void);           // TVC RESET

// Put a disk image into a drive (0 = A). NULL on success or an error text.
const char *hbf_insert(int drive, uint8_t *image, size_t size, bool writable);

// Core 0, from hbf_poll(): a sector of the image has changed (disk_mode.c)
void hbf_sector_written(int drive, uint32_t lba);

void hbf_poll(void);            // Core 0, as often as possible

static inline uint8_t hbf_mem_read(uint32_t addr) {         // addr: 0..0x1FFF
    return ((addr & 0x1000u) ? hbf.high : hbf.low)[addr & 0x0FFFu];
}
static inline void hbf_mem_write(uint32_t addr, uint8_t v) {
    if ((addr & 0x1000u) && !hbf.bank) hbf.ram[addr & 0x0FFFu] = v;
}
uint8_t hbf_io_read(uint32_t reg);                          // reg: 0..15
void hbf_io_write(uint32_t reg, uint8_t v);

#endif // HBF_H
