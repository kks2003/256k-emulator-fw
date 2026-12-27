#ifndef DISK_MODE_H
#define DISK_MODE_H

// -----------------------------------------------------------------------------
// Disk mode: the TVC itself runs VT-DOS or UPM, the card is its disk drive
// -----------------------------------------------------------------------------
// The Commander puts the .DSK images into the drives and calls disk_mode_start().
// The bridge program on the TVC (tvc_boot.asm) sees in REG_DISK_MODE that the disks
// are ready, copies a few bytes to its own RAM, writes the register (from then on
// the card answers as an HBF disk card) and does a cold reset.
// Way back: ESC held during a RESET of the TVC (hbf_boot.asm).
//
// Files on the pendrive: /roms/hbf.rom (version 1.2) and /roms/vtdos12.rom or
// /roms/upm.rom (the 16 kB program modules, .crt is accepted too).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hbf_dos.h"

extern volatile bool disk_mode_ready;   // set by Core 0: the TVC may switch over
extern volatile bool disk_mode_active;  // Core 1: the card is a disk card now

// Place of the image in PSRAM (NULL without PSRAM); what was there is ejected
uint8_t *disk_mode_image_buffer(int drive, size_t *max_size);
// The image is there: NULL or an error text (then the drive is empty)
const char *disk_mode_insert(int drive, size_t size);
void disk_mode_eject(void);             // the PSRAM is needed for something else
bool disk_mode_has_disk(int drive);

// NULL or an error text; then disk_mode_ready = true lets the TVC start
const char *disk_mode_start(hbf_system_t system);

#endif // DISK_MODE_H
