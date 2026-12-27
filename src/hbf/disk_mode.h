#ifndef DISK_MODE_H
#define DISK_MODE_H

// -----------------------------------------------------------------------------
// Disk mode: the TVC itself runs VT-DOS or UPM, the card is its disk drive
// -----------------------------------------------------------------------------
// The Commander puts the .DSK images into the drives and calls disk_mode_start().
// The bridge program on the TVC (tvc_boot.asm) sees in REG_DISK_MODE that the disks
// are ready, copies a few bytes to its own RAM, writes the register (from then on
// the card answers as an HBF disk card) and does a cold reset.
// A disk is written back to its file about a second after the TVC's last write
// (only the changed sectors); a read-only file is a write-protected disk.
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

// Place of the image of this file in PSRAM; what was there is written back and
// ejected. NULL on success or an error text.
const char *disk_mode_image_buffer(int drive, uint8_t **dst, size_t *max_size);
// The image is there: NULL or an error text (then the drive is empty)
const char *disk_mode_insert(int drive, const char *path, size_t size);
// The TVC's disk accesses (main.c), called while the pendrive works
void disk_mode_service(void);
// Core 0's main loop, always: writes changed sectors back
void disk_mode_poll(void);
bool disk_mode_flush(void);             // at once; false: something could not be written
void disk_mode_eject(void);             // the PSRAM is needed for something else
bool disk_mode_has_disk(int drive);

// The Commander works on the files in an image. The image is the one in drive A: or
// B: if it is this file (then *size is not 0), or it has to be loaded to *img and
// told with disk_mode_edit_loaded().
const char *disk_mode_edit(const char *path, uint8_t **img, size_t *max_size, size_t *size);
const char *disk_mode_edit_loaded(const char *path, size_t size);
void disk_mode_edit_changed(uint32_t lba);
bool disk_mode_edit_writable(void);
bool disk_mode_edit_in_drive(void);
bool disk_mode_edit_end(void);          // false: the changes could not be written
// A new file with an empty 720 kB disk
const char *disk_mode_new_disk(const char *path, bool upm);

// NULL or an error text; then disk_mode_ready = true lets the TVC start
const char *disk_mode_start(hbf_system_t system);

#endif // DISK_MODE_H
