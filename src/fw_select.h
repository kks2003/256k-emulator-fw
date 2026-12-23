#ifndef FW_SELECT_H
#define FW_SELECT_H

#include <stdbool.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Multi-firmware support
// -----------------------------------------------------------------------------
// The card's flash holds several complete firmware images ("slots"):
//
//   slot 0  0x10000000  this multi-emulator firmware (boots by default)
//   slot 1  0x10080000  original TVC256k++ firmware (dikdom/tvc256kplusplus),
//                       rebuilt from source and linked to run at this address
//   ...     (more slots can be added below 1 MB)
//   0x10100000..       the existing 15 MB LittleFS flash drive (never touched)
//
// Every image is linked to run from its own flash address, so no address
// translation is used: the original firmware reads its LittleFS drive through
// absolute XIP addresses, which translation would break.
//
// Selecting a slot stores it in a watchdog scratch register and reboots; at
// the very start of main() this firmware jumps into the selected image. The
// scratch registers survive watchdog reboots (also the original firmware's
// own "double reset" reboot) but are cleared at power-on, so switching the TVC
// off and on returns to slot 0. Holding the TVC's RESET button for 3 seconds
// in the original firmware does the same (return_to_menu_if_reset_held()).

#define FW_SLOT_MAIN      0
#define FW_SLOT_ORIGINAL  1
#define FW_SLOT_COUNT     2

// REG_EMU_COMMAND values 0x10 + n: reboot into firmware slot n
#define EMU_CMD_BOOT_SLOT_BASE 0x10

// Call first thing in main(): jumps into the selected firmware, if any.
void fw_select_boot_check(void);

// True if slot n holds a plausible firmware image.
bool fw_select_slot_valid(uint8_t slot);

// Remember slot n and reboot into it (does not return if the slot is valid).
void fw_select_reboot_into(uint8_t slot);

#endif // FW_SELECT_H
