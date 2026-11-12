#ifndef SYSROM_H
#define SYSROM_H

#include <stddef.h>
#include <stdint.h>

// System ROMs that may not be distributed with the firmware (Primo,
// HT-1080Z, ...) are read from the USB pendrive, from the folder /roms.
// Loads exactly `size` bytes of the first existing file of `names` (NULL
// terminated, e.g. {"primo.rom", "primob64.rom", NULL}) into dst.
// Returns NULL on success, otherwise a short error text (<= 28 chars).
const char *sysrom_load(const char *const *names, uint8_t *dst, size_t size);

#endif // SYSROM_H
