#include "emu_mem.h"
#include "../orig-fw/tvc256kpp/psram.h" // PSRAM driver of the original firmware (GPL-3.0-or-later)

uint8_t emu_machine_ram_mem[EMU_MACHINE_RAM_SIZE] __attribute__((aligned(4)));
static bool psram_present = false;
static int machine_ram_owner = EMU_OWNER_NONE;

uint8_t *emu_machine_ram(void) {
    return emu_machine_ram_mem;
}

void emu_machine_ram_claim(int owner) {
    machine_ram_owner = owner;
}

int emu_machine_ram_owner(void) {
    return machine_ram_owner;
}

bool emu_psram_init(void) {
    psram_present = (psram_setup() == 0) && (psram_size() >= (8u << 20));
    return psram_present;
}

bool emu_psram_ok(void) {
    return psram_present;
}

uint8_t *emu_psram(uint32_t offset) {
    return psram_present ? (uint8_t *)(PSRAM_BASE + offset) : NULL;
}
