#include "disk_mode.h"
#include "hbf.h"
#include "emu_mem.h"
#include "sysrom.h"
#include "cartsave.h"
#include "gameboy.h"
#include "nes/nes.h"

volatile bool disk_mode_ready = false;
volatile bool disk_mode_active = false;

static uint32_t image_size[HBF_DRIVES];

// The cartridge area of the PSRAM, 1 MB for each drive
static uint8_t *image(int drive) {
    return emu_psram(EMU_PSRAM_GB_ROM + (uint32_t)drive * HBF_IMAGE_MAX);
}

uint8_t *disk_mode_image_buffer(int drive, size_t *max_size) {
    cartsave_detach(&cartsave_gb);      // (the Commander has saved them)
    cartsave_detach(&cartsave_nes);
    gameboy_eject();
    nes_eject();
    image_size[drive] = 0;
    *max_size = HBF_IMAGE_MAX;
    return image(drive);
}

const char *disk_mode_insert(int drive, size_t size) {
    const char *err = hbf_insert(drive, image(drive), size);
    image_size[drive] = err ? 0 : (uint32_t)size;
    return err;
}

void disk_mode_eject(void) {
    for (int i = 0; i < HBF_DRIVES; i++) image_size[i] = 0;
}

bool disk_mode_has_disk(int drive) {
    return image_size[drive] != 0;
}

const char *disk_mode_start(hbf_system_t system) {
    static const char *const hbf_names[] = { "hbf.rom", "hbf12.rom", NULL };
    static const char *const vt_names[] = { "vtdos12.rom", "vtdos12.crt", "vtdos.rom", "vtdos.crt", NULL };
    static const char *const upm_names[] = { "upm.rom", "upm.crt", NULL };

    disk_mode_ready = false;
    emu_machine_ram_claim(EMU_OWNER_DISK);
    uint8_t *rom = emu_machine_ram(), *ram = rom + HBF_ROM_SIZE, *module = ram + HBF_RAM_SIZE;
    const char *err = sysrom_load(hbf_names, rom, HBF_ROM_SIZE);
    if (!err) err = sysrom_load(system == HBF_UPM ? upm_names : vt_names, module, HBF_MODULE_SIZE);
    if (!err) err = hbf_dos_prepare(system, rom, module);
    if (err) return err;
    hbf_init(rom, ram, module);
    for (int i = 0; i < HBF_DRIVES; i++) {
        if (image_size[i]) hbf_insert(i, image(i), image_size[i]);
    }
    disk_mode_ready = true;
    return NULL;
}
