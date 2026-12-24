#include "cartsave.h"
#include "commander.h"
#include "usb_host.h"
#include "ff.h"
#include "emu_mem.h"
#include "pico/time.h"

#include <stdio.h>
#include <string.h>

#define LOOK_MS      2000
#define RETRY_LOOKS  5       // after a failed write: wait 10 s

cartsave_t cartsave_gb, cartsave_sms, cartsave_nes;
static cartsave_t *const all[] = { &cartsave_gb, &cartsave_sms, &cartsave_nes };
#define COUNT (sizeof(all) / sizeof(all[0]))

static uint32_t last_look;
static int retry_looks;

// Anything to look at? The cartridge RAM of the SMS and the NES is part of the machine RAM: once
// another machine has taken that over, it must never reach the save file.
static bool pending(cartsave_t *s) {
    int owner = (s == &cartsave_sms) ? EMU_OWNER_SMS : (s == &cartsave_nes) ? EMU_OWNER_NES : EMU_OWNER_NONE;
    if (owner != EMU_OWNER_NONE && s->path[0] && emu_machine_ram_owner() != owner) cartsave_detach(s);
    return s->path[0] && s->touched;
}

// The RAM is word aligned, sizes are multiples of 512
static uint32_t hash_ram(const cartsave_t *s) {
    const uint32_t *p = (const uint32_t *)s->ram;
    uint32_t h = 0x811C9DC5u;
    for (uint32_t i = 0; i < s->size / 4; i++) {
        h = (h ^ p[i]) * 0x01000193u;
        h = (h << 13) | (h >> 19);
    }
    return h;
}

static void temp_path(const cartsave_t *s, char *out) {
    strcpy(out, s->path);
    memcpy(out + strlen(out) - 3, "sv~", 3);
}

// Read a save file into the RAM. A shorter one fills the beginning, of a longer
// one (other emulators append a clock) the beginning is used.
static FRESULT read_file(cartsave_t *s, const char *path) {
    FIL fil;
    FRESULT res = f_open(&fil, path, FA_READ);
    if (res != FR_OK) return res;
    size_t bounce_size;
    uint8_t *bounce = commander_bounce_buffer(&bounce_size);
    uint32_t want = (f_size(&fil) < s->size) ? (uint32_t)f_size(&fil) : s->size;
    for (uint32_t done = 0; done < want && res == FR_OK; ) {
        UINT chunk = (want - done < bounce_size) ? (UINT)(want - done) : (UINT)bounce_size, got = 0;
        res = f_read(&fil, bounce, chunk, &got);
        if (res == FR_OK && got != chunk) res = FR_DISK_ERR;
        if (res == FR_OK) memcpy(s->ram + done, bounce, chunk);
        done += chunk;
    }
    f_close(&fil);
    return res;
}

static uint32_t used_size(const cartsave_t *s) {
    if (!s->trim) return s->size;
    uint32_t last = s->size;
    while (last > 0 && s->ram[last - 1] == 0) last--;
    uint32_t size = 0x2000;
    while (size < last) size *= 2;
    return size < s->size ? size : s->size;
}

static FRESULT write_file(const cartsave_t *s) {
    char tmp[sizeof(s->path)];
    temp_path(s, tmp);
    FIL fil;
    FRESULT res = f_open(&fil, tmp, FA_WRITE | FA_CREATE_ALWAYS);
    if (res != FR_OK) return res;
    size_t bounce_size;
    uint8_t *bounce = commander_bounce_buffer(&bounce_size);
    uint32_t size = used_size(s);
    for (uint32_t done = 0; done < size && res == FR_OK; ) {
        UINT chunk = (size - done < bounce_size) ? (UINT)(size - done) : (UINT)bounce_size, put = 0;
        memcpy(bounce, s->ram + done, chunk);
        res = f_write(&fil, bounce, chunk, &put);
        if (res == FR_OK && put != chunk) res = FR_DENIED;     // pendrive full
        done += chunk;
    }
    FRESULT closed = f_close(&fil);
    if (res == FR_OK) res = closed;
    if (res != FR_OK) {
        if (res == FR_DENIED) f_unlink(tmp);                   // (full: give the space back)
        return res;
    }
    res = f_unlink(s->path);
    if (res == FR_OK || res == FR_NO_FILE) res = f_rename(tmp, s->path);
    return res;
}

const char *cartsave_attach(cartsave_t *s, const char *rom_path, uint8_t *ram, size_t size, bool trim) {
    static char err[40];
    cartsave_detach(s);
    if (!ram || size == 0) return NULL;

    const char *dot = strrchr(rom_path, '.');
    size_t len = dot ? (size_t)(dot - rom_path) : strlen(rom_path);
    if (len + 5 > sizeof(s->path)) return "Túl hosszú név a mentéshez";
    memcpy(s->path, rom_path, len);
    strcpy(s->path + len, ".sav");
    s->ram = ram;
    s->size = (uint32_t)size;
    s->trim = trim;

    FRESULT res = read_file(s, s->path);
    if (res == FR_NO_FILE) {
        // switched off between deleting the old file and renaming the new one?
        char tmp[sizeof(s->path)];
        temp_path(s, tmp);
        res = read_file(s, tmp);
        if (res == FR_NO_FILE) res = FR_OK;     // no save yet
    }
    if (res != FR_OK) {
        cartsave_detach(s);
        snprintf(err, sizeof(err), "Mentés nem olvasható (%d)", (int)res);
        return err;
    }
    s->saved_hash = s->seen_hash = hash_ram(s);
    return NULL;
}

void cartsave_detach(cartsave_t *s) {
    s->path[0] = '\0';
    s->touched = false;
}

static bool save(cartsave_t *s, uint32_t hash) {
    if (!usb_is_drive_mounted() || write_file(s) != FR_OK) {
        s->touched = true;                      // try again later
        retry_looks = RETRY_LOOKS;
        return false;
    }
    s->saved_hash = hash;
    return true;
}

void cartsave_poll(void) {
    uint32_t now = to_ms_since_boot(get_absolute_time());
    if (now - last_look < LOOK_MS) return;
    last_look = now;
    if (retry_looks > 0) { retry_looks--; return; }
    for (size_t i = 0; i < COUNT; i++) {
        cartsave_t *s = all[i];
        if (!pending(s)) continue;
        s->touched = false;
        uint32_t h = hash_ram(s);
        if (h != s->seen_hash) {
            s->seen_hash = h;                   // changing: look again
            s->touched = true;
        } else if (h != s->saved_hash) {
            save(s, h);
        }
    }
}

bool cartsave_flush(void) {
    bool ok = true;
    for (size_t i = 0; i < COUNT; i++) {
        cartsave_t *s = all[i];
        if (!pending(s)) continue;
        s->touched = false;
        uint32_t h = hash_ram(s);
        s->seen_hash = h;
        if (h != s->saved_hash && !save(s, h)) ok = false;
    }
    return ok;
}
