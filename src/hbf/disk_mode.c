#include "disk_mode.h"
#include "hbf.h"
#include "emu_mem.h"
#include "sysrom.h"
#include "cartsave.h"
#include "gameboy.h"
#include "nes/nes.h"
#include "commander.h"
#include "hbf/image_fs.h"
#include "usb_host.h"
#include "ff.h"
#include "pico/time.h"
#include <string.h>

volatile bool disk_mode_ready = false;
volatile bool disk_mode_active = false;

#define SETTLE_MS  1000     // wait until the TVC has finished writing
#define RETRY_MS   5000

#define DISKS   (HBF_DRIVES + 1)    // the last: only open in the Commander
#define EDITED  HBF_DRIVES

static struct {
    uint32_t size;          // 0: empty
    uint32_t file_size;     // (formatting may make the image larger than its file)
    bool writable, changed;
    char path[232];
    uint32_t dirty[HBF_IMAGE_MAX / 512 / 32];
} disks[DISKS];
static int edited = EDITED;

static uint32_t next_write;     // time of the next write-back

// The cartridge area of the PSRAM, 1 MB for each disk
static uint8_t *image(int drive) {
    return emu_psram(EMU_PSRAM_GB_ROM + (uint32_t)drive * HBF_IMAGE_MAX);
}

static uint32_t now_ms(void) {
    return to_ms_since_boot(get_absolute_time());
}

static void mark(int drive, uint32_t lba) {
    disks[drive].dirty[lba / 32] |= 1u << (lba % 32);
    disks[drive].changed = true;
}

void hbf_sector_written(int drive, uint32_t lba) {
    mark(drive, lba);
    const hbf_drive_t *d = &hbf.drive[drive];
    uint32_t size = (uint32_t)d->cylinders * d->heads * d->sectors * 512u;
    if (size > disks[drive].size) {     // formatted with 80 tracks instead of 40
        memset(image(drive) + disks[drive].size, 0xE5, size - disks[drive].size);
        for (uint32_t s = disks[drive].size / 512; s < size / 512; s++) mark(drive, s);
        disks[drive].size = size;
    }
    next_write = now_ms() + SETTLE_MS;
}

// Write the changed sectors into the file. The TVC may go on meanwhile: hbf_poll()
// is called while the pendrive works (main_loop_task), a sector that is changed
// again gets its bit again.
static bool write_back(int drive) {
    if (!disks[drive].changed) return true;
    if (!usb_is_drive_mounted()) return false;
    disks[drive].changed = false;
    FIL fil;
    FRESULT res = f_open(&fil, disks[drive].path, FA_WRITE | FA_OPEN_EXISTING);
    if (res == FR_OK && f_size(&fil) != disks[drive].file_size) res = FR_INVALID_OBJECT;     // another file
    else if (res != FR_OK) {
        disks[drive].changed = true;
        return false;
    }
    size_t room;
    uint8_t *bounce = commander_bounce_buffer(&room);
    uint32_t *dirty = disks[drive].dirty, sectors = disks[drive].size / 512;
    for (uint32_t s = 0; s < sectors && res == FR_OK; ) {
        uint32_t n = 0;
        while (n < room / 512 && s + n < sectors && (dirty[(s + n) / 32] & (1u << ((s + n) % 32)))) {
            dirty[(s + n) / 32] &= ~(1u << ((s + n) % 32));
            n++;
        }
        if (n == 0) {
            s++;
            continue;
        }
        UINT put = 0;
        memcpy(bounce, image(drive) + s * 512, n * 512);
        res = f_lseek(&fil, (FSIZE_t)s * 512);
        if (res == FR_OK) res = f_write(&fil, bounce, n * 512, &put);
        if (res == FR_OK && put != n * 512) res = FR_DENIED;
        if (res != FR_OK) {
            for (uint32_t k = 0; k < n; k++) dirty[(s + k) / 32] |= 1u << ((s + k) % 32);
        }
        s += n;
    }
    disks[drive].file_size = (uint32_t)f_size(&fil);
    FRESULT closed = f_close(&fil);
    if (res == FR_OK) res = closed;
    if (res != FR_OK) disks[drive].changed = true;
    return res == FR_OK;
}

bool disk_mode_flush(void) {
    bool ok = true;
    for (int i = 0; i < DISKS; i++) {
        if (!write_back(i)) ok = false;
    }
    return ok;
}

void disk_mode_poll(void) {
    if (!disks[0].changed && !disks[1].changed) return;     // (the third: at once)
    if ((int32_t)(now_ms() - next_write) < 0) return;
    if (!disk_mode_flush()) next_write = now_ms() + RETRY_MS;
}

static void eject(int drive) {
    if (drive < HBF_DRIVES) hbf.drive[drive].image = NULL;
    memset(&disks[drive], 0, sizeof(disks[drive]));
}

// The cartridge area is used for disks now
static const char *take_psram(void) {
    if (!emu_psram_ok()) return "Nincs PSRAM a kártyán";
    cartsave_detach(&cartsave_gb);      // (the Commander has saved them)
    cartsave_detach(&cartsave_nes);
    gameboy_eject();
    nes_eject();
    return NULL;
}

const char *disk_mode_image_buffer(int drive, uint8_t **dst, size_t *max_size) {
    static bool warned;
    if (!write_back(drive) && !warned) {
        warned = true;
        return drive ? "B: nincs mentve! Újra: eldobja" : "A: nincs mentve! Újra: eldobja";
    }
    warned = false;
    const char *err = take_psram();
    if (err) return err;
    eject(drive);
    *dst = image(drive);
    *max_size = HBF_IMAGE_MAX;
    return NULL;
}

// Remember the file of an image; false: the path is too long
static bool set_file(int drive, const char *path, size_t size) {
    if (strlen(path) >= sizeof(disks[drive].path)) return false;
    FILINFO info;
    strcpy(disks[drive].path, path);
    disks[drive].writable = f_stat(path, &info) == FR_OK && !(info.fattrib & AM_RDO);
    disks[drive].size = disks[drive].file_size = (uint32_t)size;
    return true;
}

const char *disk_mode_insert(int drive, const char *path, size_t size) {
    // the same file cannot be in both drives
    int other = 1 - drive;
    if (disks[other].size && strcmp(disks[other].path, path) == 0) return other ? "Ez a lemez a B:-ben van" : "Ez a lemez az A:-ban van";
    if (!set_file(drive, path, size)) return "Túl hosszú útvonal";
    const char *err = hbf_insert(drive, image(drive), size, disks[drive].writable);
    if (err) disks[drive].size = 0;
    return err;
}

const char *disk_mode_edit(const char *path, uint8_t **img, size_t *max_size, size_t *size) {
    *size = 0;
    *max_size = HBF_IMAGE_MAX;
    for (edited = 0; edited < HBF_DRIVES; edited++) {
        if (disks[edited].size && strcmp(disks[edited].path, path) == 0) {
            *size = disks[edited].size;
            *img = image(edited);
            return NULL;
        }
    }
    eject(EDITED);
    *img = image(EDITED);
    return take_psram();
}

const char *disk_mode_edit_loaded(const char *path, size_t size) {
    return set_file(EDITED, path, size) ? NULL : "Túl hosszú útvonal";
}

void disk_mode_edit_changed(uint32_t lba) {
    mark(edited, lba);
}

bool disk_mode_edit_writable(void) {
    return disks[edited].writable;
}

bool disk_mode_edit_in_drive(void) {
    return edited != EDITED;
}

bool disk_mode_edit_end(void) {
    bool ok = write_back(edited);
    if (ok) {
        eject(EDITED);
        edited = EDITED;
    }
    return ok;
}

const char *disk_mode_new_disk(const char *path, bool upm) {
    FIL fil;
    FRESULT res = f_open(&fil, path, FA_WRITE | FA_CREATE_NEW);
    if (res != FR_OK) return res == FR_EXIST ? "Már van ilyen nevű fájl" : "A lemez nem hozható létre";
    size_t room;
    uint8_t *bounce = commander_bounce_buffer(&room);
    uint32_t id = time_us_32();
    for (uint32_t s = 0; s < IMAGE_FS_NEW_SECTORS && res == FR_OK; ) {
        uint32_t n = 0;
        UINT put = 0;
        for (; n < room / 512 && s < IMAGE_FS_NEW_SECTORS; n++, s++) image_fs_blank_sector(upm, s, id, bounce + n * 512);
        res = f_write(&fil, bounce, n * 512, &put);
        if (res == FR_OK && put != n * 512) res = FR_DENIED;
    }
    FRESULT closed = f_close(&fil);
    if (res == FR_OK) res = closed;
    if (res == FR_OK) return NULL;
    f_unlink(path);
    return res == FR_DENIED ? "Megtelt a pendrive" : "Írási hiba";
}

void disk_mode_eject(void) {
    disk_mode_flush();
    for (int i = 0; i < HBF_DRIVES; i++) eject(i);
}

bool disk_mode_has_disk(int drive) {
    return disks[drive].size != 0;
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
        if (disks[i].size) hbf_insert(i, image(i), disks[i].size, disks[i].writable);
    }
    return NULL;
}
