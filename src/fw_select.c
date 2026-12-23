#include "fw_select.h"

#include "pico/stdlib.h"
#include "hardware/watchdog.h"
#include "hardware/sync.h"
#include "hardware/structs/nvic.h"
#include "hardware/structs/scb.h"
#include "hardware/structs/systick.h"
#include "hardware/regs/addressmap.h"
#include "hardware/structs/powman.h"

uint8_t fw_select_diag[3];

#define FW_SELECT_MAGIC 0x54564346u // "FCVT"

// Flash address of each slot's image (vector table at the start of the image)
static const uint32_t fw_slot_addr[FW_SLOT_COUNT] = {
    XIP_BASE + 0x00000000u, // FW_SLOT_MAIN
    XIP_BASE + 0x00080000u, // FW_SLOT_ORIGINAL
};
#define FW_SLOT_MAX_SIZE 0x80000u

bool fw_select_slot_valid(uint8_t slot) {
    if (slot >= FW_SLOT_COUNT) return false;
    const volatile uint32_t *vt = (const volatile uint32_t *)fw_slot_addr[slot];
    uint32_t sp = vt[0];
    uint32_t pc = vt[1];
    // Initial SP must point into SRAM, the reset handler (Thumb, odd address)
    // into this slot's own flash area. Erased flash (0xFFFFFFFF) fails both.
    bool sp_ok = (sp > SRAM_BASE) && (sp <= SRAM_END);
    bool pc_ok = (pc & 1u) &&
                 ((pc & ~1u) >= fw_slot_addr[slot]) &&
                 ((pc & ~1u) < fw_slot_addr[slot] + FW_SLOT_MAX_SIZE);
    return sp_ok && pc_ok;
}

static void __attribute__((noreturn)) jump_to_image(uint32_t image_addr) {
    const volatile uint32_t *vt = (const volatile uint32_t *)image_addr;
    uint32_t sp = vt[0];
    uint32_t pc = vt[1];

    (void)save_and_disable_interrupts();

    // Leave the core as close to its reset state as we can
    systick_hw->csr = 0;
    for (unsigned i = 0; i < count_of(nvic_hw->icer); i++) {
        nvic_hw->icer[i] = 0xFFFFFFFFu; // disable all IRQs
        nvic_hw->icpr[i] = 0xFFFFFFFFu; // clear pending IRQs
    }
    scb_hw->vtor = image_addr;
    __dsb();
    __isb();

    __asm volatile(
        "msr msplim, %2\n"   // our stack limit must not apply to the new stack
        "msr msp, %0\n"
        "cpsie i\n"          // reset state: PRIMASK = 0 (all NVIC lines are off)
        "bx %1\n"
        :
        : "r"(sp), "r"(pc), "r"(0)
        : "memory");
    __builtin_unreachable();
}

void fw_select_boot_check(void) {
    uint32_t reason = powman_hw->chip_reset;
    fw_select_diag[0] = (uint8_t)watchdog_hw->scratch[2];
    fw_select_diag[1] = (uint8_t)(reason >> 16);
    fw_select_diag[2] = (uint8_t)(reason >> 24);
    if (watchdog_hw->scratch[0] != FW_SELECT_MAGIC) {
        watchdog_hw->scratch[2] = 0;
        return;
    }

    uint8_t slot = (uint8_t)watchdog_hw->scratch[1];
    if (slot != FW_SLOT_MAIN && fw_select_slot_valid(slot)) {
        // Keep the selection: the original firmware reboots itself on a TVC
        // double reset and must come back up as itself, not as slot 0.
        watchdog_hw->scratch[2] = 0x20;
        jump_to_image(fw_slot_addr[slot]);
    }
    fw_select_diag[0] = 0xE2;

    // Slot 0 or an empty/invalid slot: forget the selection, run normally
    watchdog_hw->scratch[0] = 0;
    watchdog_hw->scratch[1] = 0;
}

// The caller has checked the slot (fw_slots_valid, read at boot). It is not
// read again here: the flash may be busy with the other core's work.
void __not_in_flash_func(fw_select_reboot_into)(uint8_t slot) {
    watchdog_hw->scratch[0] = FW_SELECT_MAGIC;
    watchdog_hw->scratch[1] = slot;
    watchdog_hw->scratch[2] = 0x10;
    watchdog_reboot(0, 0, 0);
    while (true) {
        tight_loop_contents();
    }
}
