#ifndef HBF_DOS_H
#define HBF_DOS_H

// Prepares the disk ROM and the DOS modules for the card (no hardware access).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HBF_MODULE_SIZE 0x4000u

typedef enum { HBF_BASIC = 0, HBF_VTDOS, HBF_UPM } hbf_system_t;

// All images are patched in place. module: the VT-DOS or UPM program module, 16 kB
// (not used with HBF_BASIC). NULL on success or an error text.
const char *hbf_dos_prepare(hbf_system_t system, uint8_t *rom, uint8_t *module);

#endif // HBF_DOS_H
