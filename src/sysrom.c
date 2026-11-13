#include "sysrom.h"
#include "usb_host.h"
#include "ff.h"
#include <stdio.h>

const char *sysrom_load(const char *const *names, uint8_t *dst, size_t size) {
    static char err[48];
    if (!usb_is_drive_mounted()) return "Nincs pendrive (ROM kell)";

    for (const char *const *n = names; *n; n++) {
        char path[64];
        snprintf(path, sizeof(path), "0:/roms/%s", *n);
        FIL fil;
        if (f_open(&fil, path, FA_READ) != FR_OK) continue;

        UINT got = 0;
        FRESULT res = (f_size(&fil) >= size) ? f_read(&fil, dst, (UINT)size, &got) : FR_INVALID_OBJECT;
        f_close(&fil);
        if (res != FR_OK || got != size) {
            snprintf(err, sizeof(err), "Hibás ROM: %.16s", *n);
            return err;
        }
        return NULL;
    }
    snprintf(err, sizeof(err), "Hiányzik: /roms/%.13s", names[0]);
    return err;
}
