#include "commander.h"
#include "usb_host.h"
#include "ff.h"
#include "spectrum.h"
#include "gameboy.h"
#include "cartsave.h"
#include "emu_mem.h"
#include "primo/primo.h"
#include "ht1080z/ht1080z.h"
#include "sg1000/sg1000.h"
#include "coleco/coleco.h"
#include "msx/msx.h"
#include "sms/sms.h"
#include "jupace/jupace.h"
#include "cpc/cpc.h"
#include "nes/nes.h"
#include "a2600/a2600.h"
#include "zx81/zx81.h"
#include <string.h>
#include "hbf/disk_mode.h"
#include "hbf/hbf.h"
#include "hbf/image_fs.h"
#include <stdio.h>
#include "pico/stdlib.h"
#include <stdarg.h>

extern const uint8_t sinclair_48k_rom[];

#define MAX_FILES 2000      // per folder
#define VISIBLE_FILES 16

static bool active = false;
static char current_path[128] = "0:/";
// Full (long) file names: a name cut to the display width can't be opened.
#define MAX_NAME_LEN 96
// The names are in PSRAM, in the order of the drive; entries[] holds their
// numbers in the order of the list.
#define ENTRY_DIR 0x8000u
_Static_assert(MAX_FILES * MAX_NAME_LEN <= EMU_PSRAM_DIR_MAX, "file list too long");
static uint16_t entries[MAX_FILES];
static int file_count = 0;

static char *name_slot(uint16_t entry) {
    return (char *)emu_psram(EMU_PSRAM_DIR) + (size_t)(entry & ~ENTRY_DIR) * MAX_NAME_LEN;
}
static const char *file_name(int idx) { return name_slot(entries[idx]); }
static bool is_directory(int idx) { return (entries[idx] & ENTRY_DIR) != 0; }

static void add_entry(const char *name, bool dir) {
    entries[file_count] = (uint16_t)(file_count | (dir ? ENTRY_DIR : 0));
    strcpy(name_slot(entries[file_count]), name);
    file_count++;
}
static int selected_idx = 0;
static int scroll_offset = 0;

static int input_cooldown = 0;
static bool lock_latched = false;
static bool esc_latched = false;
static bool save_latched = true;
static bool b_latched = true;
static int target_drive = 0;        // disk modes: 0 = A: (and start), 1 = B:

// Last load error (shown under the file list), empty if none
static char status_msg[64] = "";
static bool status_good = false;    // not an error: another colour
static char disk_name[2][28];       // disk modes: what is in drive A: and B:
static uint8_t *shown_fb = NULL;    // the picture on the screen now
static void draw_status(uint8_t *fb);

// What the Commander loads: Spectrum snapshots or Game Boy ROMs.
// Each mode remembers its own folder.
static int mode = COMMANDER_MODE_SPECTRUM;
static char saved_path[COMMANDER_MODE_COUNT][128];  // "" = root

static bool has_extension(const char *name, const char *ext);

// Per mode: title and the listed / loadable extensions (space separated)
typedef struct {
    const char *title;
    const char *exts;
} commander_mode_info_t;

static const commander_mode_info_t mode_info[COMMANDER_MODE_COUNT] = {
    [COMMANDER_MODE_SPECTRUM] = { "ZX SPECTRUM",  ".SNA .Z80 .TAP .TZX" },
    [COMMANDER_MODE_GAMEBOY]  = { "GAME BOY",     ".GB .GBC" },
    [COMMANDER_MODE_PRIMO]    = { "PRIMO",        ".PTP .PRI .PP" },
    [COMMANDER_MODE_HT1080Z]  = { "HT-1080Z",     ".CAS .CMD" },
    [COMMANDER_MODE_SG1000]   = { "SEGA SG-1000", ".SG" },
    [COMMANDER_MODE_COLECO]   = { "COLECOVISION", ".COL" },
    [COMMANDER_MODE_MSX]      = { "MSX1",         ".ROM .MX1" },
    [COMMANDER_MODE_SMS]      = { "MASTER SYSTEM", ".SMS" },
    [COMMANDER_MODE_GG]       = { "GAME GEAR",    ".GG" },
    [COMMANDER_MODE_JUPACE]   = { "JUPITER ACE",  ".TAP" },
    [COMMANDER_MODE_CPC]      = { "AMSTRAD CPC",  ".DSK .CDT .SNA" },
    [COMMANDER_MODE_NES]      = { "NINTENDO NES", ".NES" },
    [COMMANDER_MODE_A2600]    = { "ATARI 2600",   ".A26 .BIN" },
    [COMMANDER_MODE_ZX81]     = { "SINCLAIR ZX81", ".P .P81 .81" },
    [COMMANDER_MODE_VTDOS]    = { "VT-DOS",       ".DSK .IMG" },
    [COMMANDER_MODE_UPM]      = { "UPM",          ".DSK .IMG" },
};

static bool is_disk_mode(void) {
    return mode == COMMANDER_MODE_VTDOS || mode == COMMANDER_MODE_UPM;
}

// Disk modes: the files in an image, and the choice of a file to put into it
static enum { VIEW_DRIVE = 0, VIEW_IMAGE, VIEW_PICK } view = VIEW_DRIVE;
static bool letter_latched = true;      // T N D B, one press = one action
static int delete_asked = -1;           // D was pressed once on this file
static image_fs_t image_fs;
static char image_folder[128];          // where the image file is
static char image_title[128];           // its name and the folder in it
static uint32_t image_parents[8];       // the folders above the one shown
static int image_depth = 0;

static bool is_listed_file(const char *name) {
    if (view == VIEW_PICK) return true;
    const char *e = mode_info[mode].exts;
    while (*e) {
        char ext[8];
        size_t n = 0;
        while (*e && *e != ' ' && n < sizeof(ext) - 1) ext[n++] = *e++;
        ext[n] = '\0';
        while (*e == ' ') e++;
        if (n && has_extension(name, ext)) return true;
    }
    return false;
}

static void set_status(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(status_msg, sizeof(status_msg), fmt, ap);
    va_end(ap);
    status_good = false;
}

// A message that must be seen before the next frame is drawn (while a file is
// read): goes straight into the picture that is on the screen
static void show_now(void) {
    status_good = true;
    if (shown_fb && active) draw_status(shown_fb);
}

// Bounce buffer for copying files from the pendrive into PSRAM: every file
// (snapshot, ROM, tape, program) is loaded into PSRAM first (emu_mem.h)
#define BOUNCE_SIZE 4096
static uint8_t sna_buffer[BOUNCE_SIZE] __attribute__((aligned(4)));

uint8_t *commander_bounce_buffer(size_t *size) {
    *size = sizeof(sna_buffer);
    return sna_buffer;
}

static bool has_extension(const char *name, const char *ext) {
    size_t nl = strlen(name);
    size_t el = strlen(ext);
    if (nl < el) return false;
    const char *p = name + nl - el;
    for (size_t i = 0; i < el; i++) {
        char c1 = p[i];
        char c2 = ext[i];
        if (c1 >= 'a' && c1 <= 'z') c1 -= 32;
        if (c2 >= 'a' && c2 <= 'z') c2 -= 32;
        if (c1 != c2) return false;
    }
    return true;
}

// Next sort key of a UTF-8 name: upper case, accented letters as their base
// letter (Á -> A, ő -> O, ...), other non-ASCII characters after 'Z'
static int sort_key(const char **pp) {
    const uint8_t *p = (const uint8_t *)*pp;
    int c = *p;
    if (c < 0x80) {
        *pp += c ? 1 : 0;
        return (c >= 'a' && c <= 'z') ? c - 32 : c;
    }
    int len = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 1;
    int key = 0x100 + c;
    if (len == 2 && p[1]) {
        static const struct { uint8_t b1, b2; char base; } fold[] = {
            {0xC3, 0x81, 'A'}, {0xC3, 0x89, 'E'}, {0xC3, 0x8D, 'I'}, {0xC3, 0x93, 'O'}, {0xC3, 0x96, 'O'},
            {0xC5, 0x90, 'O'}, {0xC3, 0x9A, 'U'}, {0xC3, 0x9C, 'U'}, {0xC5, 0xB0, 'U'},
            {0xC3, 0xA1, 'A'}, {0xC3, 0xA9, 'E'}, {0xC3, 0xAD, 'I'}, {0xC3, 0xB3, 'O'}, {0xC3, 0xB6, 'O'},
            {0xC5, 0x91, 'O'}, {0xC3, 0xBA, 'U'}, {0xC3, 0xBC, 'U'}, {0xC5, 0xB1, 'U'},
        };
        for (size_t i = 0; i < sizeof(fold) / sizeof(fold[0]); i++) {
            if (fold[i].b1 == c && fold[i].b2 == p[1]) { key = fold[i].base; break; }
        }
    }
    for (int i = 0; i < len && p[i]; i++) (*pp)++;
    return key;
}

static int name_cmp(const char *a, const char *b) {
    for (;;) {
        int ka = sort_key(&a), kb = sort_key(&b);
        if (ka != kb || !ka) return ka - kb;
    }
}

// Folders first ("..", then A-Z), then files A-Z
static bool entry_before(uint16_t a, uint16_t b) {
    if ((a ^ b) & ENTRY_DIR) return (a & ENTRY_DIR) != 0;
    const char *na = name_slot(a), *nb = name_slot(b);
    bool ua = strcmp(na, "..") == 0, ub = strcmp(nb, "..") == 0;
    if (ua || ub) return ua && !ub;
    int c = name_cmp(na, nb);
    return c ? c < 0 : a < b;           // equal: as they come on the drive
}

static void sift_down(int root, int count) {
    for (;;) {
        int child = 2 * root + 1;
        if (child >= count) return;
        if (child + 1 < count && entry_before(entries[child], entries[child + 1])) child++;
        if (!entry_before(entries[root], entries[child])) return;
        uint16_t t = entries[root];
        entries[root] = entries[child];
        entries[child] = t;
        root = child;
    }
}

// Heap sort of the entry numbers; the names stay where they are
static void sort_entries(void) {
    for (int i = file_count / 2 - 1; i >= 0; i--) sift_down(i, file_count);
    for (int n = file_count - 1; n > 0; n--) {
        uint16_t t = entries[0];
        entries[0] = entries[n];
        entries[n] = t;
        sift_down(0, n);
    }
}

// Put the bar on an entry (the file loaded last, the folder just left)
static char reselect[MAX_NAME_LEN] = "";

static void select_by_name(const char *name) {
    for (int i = 0; name[0] && i < file_count; i++) {
        if (strcmp(file_name(i), name) != 0) continue;
        selected_idx = i;
        if (i >= VISIBLE_FILES) scroll_offset = i - VISIBLE_FILES / 2;
        if (scroll_offset > file_count - VISIBLE_FILES) scroll_offset = file_count - VISIBLE_FILES;
        if (scroll_offset < 0) scroll_offset = 0;
        return;
    }
}

static bool dir_error = false;    // status_msg is about reading the folder

static void list_image(void);

static void reload_directory(void) {
    file_count = 0;
    selected_idx = 0;
    scroll_offset = 0;
    if (view == VIEW_IMAGE) {
        list_image();
        return;
    }

    if (!usb_is_drive_mounted()) {
        return;
    }

    if (!emu_psram_ok()) {
        set_status("Nincs PSRAM a kártyán");
        return;
    }

    DIR dir;
    FILINFO fno;
    FRESULT res = f_opendir(&dir, current_path);
    if ((res == FR_NO_PATH || res == FR_INVALID_NAME) && strcmp(current_path, "0:/") != 0) {
        // the remembered folder is not on this pendrive: back to the root
        strcpy(current_path, "0:/");
        res = f_opendir(&dir, current_path);
    }
    if (res != FR_OK) {
        set_status("Pendrive olvasási hiba (%d)", (int)res);
        dir_error = true;
        return;
    }
    if (dir_error) {
        dir_error = false;
        status_msg[0] = '\0';
    }

    // Add parent directory option if not at root
    if (strcmp(current_path, "0:/") != 0 && strcmp(current_path, "0:") != 0) {
        add_entry("..", true);
    }

    // First pass: list directories
    while (file_count < MAX_FILES) {
        res = f_readdir(&dir, &fno);
        if (res != FR_OK || fno.fname[0] == 0) break;
        if (fno.fname[0] == '.') continue;
        if (fno.fattrib & (AM_HID | AM_SYS)) continue;   // e.g. "System Volume Information"
        if (strlen(fno.fname) >= MAX_NAME_LEN) continue; // could not be opened again

        if (fno.fattrib & AM_DIR) {
            add_entry(fno.fname, true);
        }
    }

    // Second pass: list snapshot files (.SNA, .Z80)
    f_rewinddir(&dir);
    while (file_count < MAX_FILES) {
        res = f_readdir(&dir, &fno);
        if (res != FR_OK || fno.fname[0] == 0) break;
        if (fno.fname[0] == '.') continue;
        if (fno.fattrib & (AM_HID | AM_SYS)) continue;
        if (strlen(fno.fname) >= MAX_NAME_LEN) continue;

        if (!(fno.fattrib & AM_DIR)) {
            if (is_listed_file(fno.fname)) {
                add_entry(fno.fname, false);
            }
        }
    }

    f_closedir(&dir);
    sort_entries();
    select_by_name(reselect);
}

void commander_init(void) {
    active = false;
    file_count = 0;
    selected_idx = 0;
    scroll_offset = 0;
    input_cooldown = 0;
    strcpy(current_path, "0:/");
}

bool commander_is_active(void) {
    return active;
}

void commander_open(void) {
    active = true;
    input_cooldown = 10;
    // The LOCK press that opened us (from the Spectrum keyboard handler) is
    // still held: treat LOCK/ESC as already pressed, otherwise the very next
    // frame would close the Commander again. They re-arm on release.
    shown_fb = NULL;                    // not drawn yet
    lock_latched = true;
    esc_latched = true;
    save_latched = true;
    b_latched = true;
    letter_latched = true;
    if (view != VIEW_DRIVE) {           // (left by a RESET)
        view = VIEW_DRIVE;
        disk_mode_edit_end();
        strcpy(current_path, image_folder);
    }
    status_msg[0] = '\0';
    bool saved = cartsave_flush();      // the game's battery RAM, before another one is loaded
    reload_directory();
    if (!saved) set_status("A játékmentés nem sikerült!");
}

void commander_close(void) {
    active = false;
}

void commander_open_mode(int new_mode) {
    if (new_mode < 0 || new_mode >= COMMANDER_MODE_COUNT) return;
    if (new_mode != mode) {
        strcpy(saved_path[mode], current_path);
        mode = new_mode;
        strcpy(current_path, saved_path[mode][0] ? saved_path[mode] : "0:/");
    }
    commander_open();
}

int commander_mode(void) {
    return mode;
}

void commander_toggle(void) {
    if (active) commander_close();
    else commander_open_mode(COMMANDER_MODE_SPECTRUM);
}

void commander_set_status(const char *msg) {
    set_status("%s", msg ? msg : "");
}

// Copy a whole file into PSRAM (dst). Returns false (status set) on error.
static bool load_file_to_psram(const char *path, uint8_t *dst, size_t max_size, size_t *out_size) {
    if (!dst) {
        set_status("Nincs PSRAM a kártyán");
        return false;
    }

    FIL fil;
    FRESULT res = f_open(&fil, path, FA_READ);
    if (res != FR_OK) {
        set_status("Nem nyitható meg (%d)", (int)res);
        return false;
    }
    FSIZE_t fsize = f_size(&fil);
    if (fsize > max_size) {
        f_close(&fil);
        set_status("Túl nagy fájl");
        return false;
    }

    // Through a RAM bounce buffer: USB/FatFS should not DMA into PSRAM
    size_t done = 0;
    int shown = -1;
    while (done < fsize) {
        int percent = (int)(done * 100 / fsize / 5) * 5;
        if (percent != shown) {
            shown = percent;
            set_status("Betöltés... %d%%", percent);
            show_now();
        }
        UINT chunk = (UINT)((fsize - done) < sizeof(sna_buffer) ? (fsize - done) : sizeof(sna_buffer));
        UINT bytes_read = 0;
        res = f_read(&fil, sna_buffer, chunk, &bytes_read);
        if (res != FR_OK || bytes_read != chunk) {
            f_close(&fil);
            set_status("Olvasási hiba (%d)", (int)res);
            return false;
        }
        memcpy(dst + done, sna_buffer, bytes_read);
        done += bytes_read;
    }
    f_close(&fil);
    set_status("Betöltve, ellenőrzés...");
    show_now();
    *out_size = (size_t)fsize;
    return true;
}

// Copy a Game Boy ROM from the pendrive into PSRAM and start it.
static void load_gameboy_rom(const char *path) {
    size_t max_size = 0, size = 0;
    uint8_t *dst = gameboy_rom_buffer(&max_size);
    cartsave_detach(&cartsave_gb);
    cartsave_detach(&cartsave_nes);     // (the NES cartridge uses the same PSRAM area)
    nes_eject();
    gameboy_eject();                    // its ROM is overwritten now
    disk_mode_eject();
    if (!load_file_to_psram(path, dst, max_size, &size)) return;

    const char *err = gameboy_start(size);
    if (!err) {
        size_t ram_size = 0;
        uint8_t *ram = gameboy_battery_ram(&ram_size);
        err = cartsave_attach(&cartsave_gb, path, ram, ram_size, false);
    }
    if (err) {
        set_status("%s", err);
        return;
    }
    status_msg[0] = '\0';
    commander_close();
}

// Primo (.PTP / .PP) and HT-1080Z (.CAS / .CMD): tape images go to PSRAM
// and are played by the machine's own LOAD / CLOAD; programs start at once.
static void load_tape_or_program(const char *path, const char *name) {
    size_t size = 0;
    const char *err;
    bool is_tape = has_extension(name, ".ptp") || has_extension(name, ".cas");
    if (is_tape) {
        if (!load_file_to_psram(path, emu_psram(EMU_PSRAM_TAPE), EMU_PSRAM_TAPE_MAX, &size)) return;
        err = (mode == COMMANDER_MODE_PRIMO) ? primo_insert_tape(emu_psram(EMU_PSRAM_TAPE), size)
                                             : ht1080z_insert_tape(emu_psram(EMU_PSRAM_TAPE), size);
    } else {
        const uint8_t *file = emu_psram(EMU_PSRAM_FILE);
        size_t got = 0;
        if (!load_file_to_psram(path, (uint8_t *)file, EMU_PSRAM_FILE_MAX, &got)) return;
        if (mode == COMMANDER_MODE_PRIMO && has_extension(name, ".pri")) {
            // .PRI -> tape image in PSRAM, then LOAD on the Primo
            char tape_name[17];
            size_t nl = 0;
            while (name[nl] && name[nl] != '.' && nl < 16) { tape_name[nl] = name[nl]; nl++; }
            tape_name[nl] = '\0';
            err = primo_pri_to_ptp(file, got, tape_name, emu_psram(EMU_PSRAM_TAPE),
                                   emu_psram_ok() ? EMU_PSRAM_TAPE_MAX : 0, &size);
            if (!err) err = primo_insert_tape(emu_psram(EMU_PSRAM_TAPE), size);
        } else {
            err = (mode == COMMANDER_MODE_PRIMO) ? primo_quickload(file, got)
                                                 : ht1080z_load_cmd(file, got);
        }
    }
    if (err) {
        set_status("%s", err);
        return;
    }
    status_msg[0] = '\0';
    commander_close();
}

// --- quick save of the Spectrum (M key): "Game 01.sna" next to the game ----------
static char spectrum_title[48];         // name of the loaded file, without extension

void commander_forget_title(void) {
    spectrum_title[0] = '\0';
}

static void remember_title(const char *name) {
    size_t n = strlen(name);
    const char *dot = strrchr(name, '.');
    if (dot) n = (size_t)(dot - name);
    // a quick save that is loaded and saved again: "Game 01" is still "Game"
    if (n > 3 && name[n - 3] == ' ' && name[n - 2] >= '0' && name[n - 2] <= '9' &&
        name[n - 1] >= '0' && name[n - 1] <= '9') n -= 3;
    if (n >= sizeof(spectrum_title)) {
        n = sizeof(spectrum_title) - 1;
        while (n > 0 && ((uint8_t)name[n] & 0xC0) == 0x80) n--;     // not inside a letter
    }
    memcpy(spectrum_title, name, n);
    spectrum_title[n] = '\0';
}

static void quick_save(const spectrum_t *spec) {
    if (!usb_is_drive_mounted()) {
        set_status("Nincs pendrive csatlakoztatva");
        return;
    }
    uint8_t *image = emu_psram(EMU_PSRAM_FILE);
    if (!image) {
        set_status("Nincs PSRAM a kártyán");
        return;
    }
    size_t size = spectrum_save_sna(spec, image);
    if (size == 0) {
        set_status("Most nem menthető, próbáld újra");
        return;
    }

    // the first free number
    char name[sizeof(spectrum_title) + 8], path[sizeof(current_path) + sizeof(name)];
    FIL fil;
    FRESULT res = FR_EXIST;
    size_t len = strlen(current_path);
    const char *slash = (current_path[len - 1] == '/') ? "" : "/";
    for (int i = 1; i <= 99 && res == FR_EXIST; i++) {
        snprintf(name, sizeof(name), "%s %02d.sna", spectrum_title[0] ? spectrum_title : "Spectrum", i);
        snprintf(path, sizeof(path), "%s%s%s", current_path, slash, name);
        res = f_open(&fil, path, FA_WRITE | FA_CREATE_NEW);
    }
    if (res == FR_EXIST) {
        set_status("Már van 99 mentés");
        return;
    }
    if (res == FR_OK) {
        for (size_t done = 0; done < size && res == FR_OK; ) {
            UINT chunk = (UINT)((size - done) < sizeof(sna_buffer) ? (size - done) : sizeof(sna_buffer)), put = 0;
            memcpy(sna_buffer, image + done, chunk);
            res = f_write(&fil, sna_buffer, chunk, &put);
            if (res == FR_OK && put != chunk) res = FR_DENIED;     // full
            done += chunk;
        }
        FRESULT closed = f_close(&fil);
        if (res == FR_OK) res = closed;
        if (res != FR_OK) f_unlink(path);
    }
    if (res == FR_DENIED) set_status("Megtelt / írásvédett pendrive");
    else if (res != FR_OK) set_status("Írási hiba (%d)", (int)res);
    if (res != FR_OK) return;
    snprintf(reselect, sizeof(reselect), "%s", name);
    reload_directory();
    set_status("Mentve: %s", name);
    status_good = true;
}

// --- the files in a disk image ---------------------------------------------------
// The list has the names as for the pendrive; the place of the directory entry is
// behind the (short) name.
#define IMAGE_AT_OFFSET 16

static void add_image_entry(const char *name, bool dir, uint32_t at) {
    add_entry(name, dir);
    memcpy(name_slot(entries[file_count - 1]) + IMAGE_AT_OFFSET, &at, sizeof(at));
}

static void list_image(void) {
    uint32_t pos = 0;
    image_file_t f;
    if (image_depth) add_entry("..", true);
    while (file_count < MAX_FILES && image_fs_next(&image_fs, &pos, &f)) add_image_entry(f.name, f.dir, f.at);
    sort_entries();
    select_by_name(reselect);
}

// false: nothing selected
static bool selected_image_file(image_file_t *f) {
    if (selected_idx >= file_count || strcmp(file_name(selected_idx), "..") == 0) return false;
    uint32_t at;
    memcpy(&at, name_slot(entries[selected_idx]) + IMAGE_AT_OFFSET, sizeof(at));
    return image_fs_get(&image_fs, at, f);
}

static void path_in(char *out, size_t size, const char *folder, const char *name) {
    size_t len = strlen(folder);
    snprintf(out, size, "%s%s%s", folder, len && folder[len - 1] == '/' ? "" : "/", name);
}

static void good_status(const char *fmt, const char *arg) {
    set_status(fmt, arg);
    status_good = true;
}

static void open_image(void) {
    char path[sizeof(current_path) + MAX_NAME_LEN + 2];
    if (selected_idx >= file_count || is_directory(selected_idx)) return;
    const char *name = file_name(selected_idx);
    path_in(path, sizeof(path), current_path, name);
    uint8_t *img;
    size_t max_size, size;
    const char *err = disk_mode_edit(path, &img, &max_size, &size);
    if (!err && size == 0) {
        if (!load_file_to_psram(path, img, max_size, &size)) return;
        err = disk_mode_edit_loaded(path, size);
    }
    if (!err) err = image_fs_open(&image_fs, img, (uint32_t)size, disk_mode_edit_changed);
    if (err) {
        set_status("%s", err);
        return;
    }
    strcpy(image_folder, current_path);
    snprintf(image_title, sizeof(image_title), "%s", name);
    snprintf(reselect, sizeof(reselect), "%s", name);
    status_msg[0] = '\0';
    image_depth = 0;
    view = VIEW_IMAGE;
    reload_directory();
}

// Changes go to the pendrive at once; ok_msg is the message if that worked
static void save_image(const char *ok_msg, const char *arg) {
    if (disk_mode_edit_in_drive()) image_fs_new_id(&image_fs, time_us_32());
    set_status("Mentés a pendrive-ra...");
    show_now();
    if (disk_mode_flush()) good_status(ok_msg, arg);
    else set_status("A lemezkép mentése sikertelen!");
}

static void close_image(void) {
    if (!disk_mode_edit_end()) {
        static bool warned;
        warned = !warned;
        if (warned) {
            set_status("Nincs mentve! ESC: eldobja");
            return;
        }
    }
    view = VIEW_DRIVE;
    strcpy(current_path, image_folder);
    snprintf(reselect, sizeof(reselect), "%.*s", (int)strcspn(image_title, "/"), image_title);
    status_msg[0] = '\0';
    reload_directory();
}

static void enter_image_folder(void) {
    image_file_t f;
    char *slash;
    if (strcmp(file_name(selected_idx), "..") == 0) {
        image_fs.folder = image_parents[--image_depth];
        slash = strrchr(image_title, '/');
        snprintf(reselect, sizeof(reselect), "%s", slash + 1);
        *slash = '\0';
    } else {
        size_t len = strlen(image_title);
        if (!selected_image_file(&f)) return;
        if (image_depth >= 8 || len + strlen(f.name) + 2 > sizeof(image_title)) {
            set_status("Túl mély mappa");
            return;
        }
        image_parents[image_depth++] = image_fs.folder;
        image_fs.folder = f.start;
        snprintf(image_title + len, sizeof(image_title) - len, "/%s", f.name);
        reselect[0] = '\0';
    }
    status_msg[0] = '\0';
    reload_directory();
}

// Image -> pendrive, next to the image
static void copy_out(void) {
    image_file_t f;
    char path[sizeof(image_folder) + 16], name[13];
    if (!selected_image_file(&f)) return;
    strcpy(name, f.name);
    for (char *p = name; *p; p++) if (strchr("*?<>|\"/\\:", *p)) *p = '_';
    path_in(path, sizeof(path), image_folder, name);
    FIL fil;
    FRESULT res = f_open(&fil, path, FA_WRITE | FA_CREATE_NEW);
    if (res == FR_EXIST) {
        set_status("Már van a pendrive-on ilyen");
        return;
    }
    if (res == FR_OK) {
        set_status("Másolás...");
        show_now();
        uint32_t done = 0;
        while (done < f.size && res == FR_OK) {
            UINT put = 0;
            size_t n = image_fs_read(&image_fs, &f, done, sna_buffer, sizeof(sna_buffer));
            if (n == 0) break;
            res = f_write(&fil, sna_buffer, (UINT)n, &put);
            if (res == FR_OK && put != n) res = FR_DENIED;
            done += (uint32_t)n;
        }
        FRESULT closed = f_close(&fil);
        if (res == FR_OK) res = closed;
        if (res != FR_OK || done < f.size) {
            f_unlink(path);
            if (res == FR_OK) {
                set_status("Hibás fájl a lemezen");
                return;
            }
        }
    }
    if (res == FR_DENIED) set_status("Megtelt / írásvédett pendrive");
    else if (res != FR_OK) set_status("Írási hiba (%d)", (int)res);
    else good_status("A pendrive-on: %s", name);
}

// Pendrive -> image (VIEW_PICK, the selected file)
static void copy_in(void) {
    char path[sizeof(current_path) + MAX_NAME_LEN + 2];
    FILINFO info;
    FIL fil;
    image_file_t f;
    path_in(path, sizeof(path), current_path, file_name(selected_idx));
    FRESULT res = f_stat(path, &info);
    if (res == FR_OK) res = f_open(&fil, path, FA_READ);
    if (res != FR_OK) {
        set_status("Nem nyitható meg (%d)", (int)res);
        return;
    }
    const char *err = info.fsize > HBF_IMAGE_MAX ? "Nem fér rá a lemezre"
                    : image_fs_create(&image_fs, file_name(selected_idx), (uint32_t)info.fsize, info.fdate, info.ftime, &f);
    if (err) {
        f_close(&fil);
        set_status("%s", err);
        return;
    }
    set_status("Másolás...");
    show_now();
    for (uint32_t done = 0; done < info.fsize && res == FR_OK; ) {
        UINT got = 0;
        res = f_read(&fil, sna_buffer, sizeof(sna_buffer), &got);
        if (res == FR_OK && (got == 0 || image_fs_write(&image_fs, &f, done, sna_buffer, got) != got)) res = FR_INT_ERR;
        done += got;
    }
    f_close(&fil);
    if (res != FR_OK) {
        image_fs_delete(&image_fs, &f);
        set_status("Olvasási hiba (%d)", (int)res);
        return;
    }
    snprintf(reselect, sizeof(reselect), "%s", f.name);
    save_image("A lemezen: %s", f.name);
    view = VIEW_IMAGE;
    reload_directory();
}

static bool image_writable(void) {
    if (disk_mode_edit_writable()) return true;
    set_status("A lemezkép írásvédett");
    return false;
}

static void delete_from_image(void) {
    image_file_t f;
    bool sure = delete_asked == selected_idx;
    delete_asked = -1;
    if (!selected_image_file(&f) || !image_writable()) return;
    if (!sure && !f.dir) {
        set_status("Törlöd? Még egy D: igen");
        delete_asked = selected_idx;
        return;
    }
    const char *err = image_fs_delete(&image_fs, &f);
    if (err) {
        set_status("%s", err);
        return;
    }
    // the bar goes to the next file
    snprintf(reselect, sizeof(reselect), "%s", selected_idx + 1 < file_count ? file_name(selected_idx + 1) : "");
    save_image("Törölve: %s", f.name);
    reload_directory();
}

static void new_disk(void) {
    char name[16], path[sizeof(current_path) + sizeof(name)];
    FILINFO info;
    FRESULT res = FR_OK;
    for (int i = 1; i <= 99 && res == FR_OK; i++) {
        snprintf(name, sizeof(name), "LEMEZ%02d.DSK", i);
        path_in(path, sizeof(path), current_path, name);
        res = f_stat(path, &info);
    }
    if (res == FR_OK) {
        set_status("Már van 99 új lemez");
        return;
    }
    set_status("Új lemez készül...");
    show_now();
    const char *err = disk_mode_new_disk(path, mode == COMMANDER_MODE_UPM);
    if (err) {
        set_status("%s", err);
        return;
    }
    snprintf(reselect, sizeof(reselect), "%s", name);
    reload_directory();
    good_status("Új üres lemez: %s", name);
}

// ESC / LOCK: one step back
static void step_back(void) {
    if (view == VIEW_PICK) {
        view = VIEW_IMAGE;
        status_msg[0] = '\0';
        reload_directory();
    } else if (view == VIEW_IMAGE) {
        close_image();
    } else {
        commander_close();
    }
}

// Letters of the disk modes; true: a key was handled
static bool disk_letters(const uint8_t *m) {
    bool t = m[2] & 0x01, n = m[6] & 0x10, d = m[4] & 0x02, b = m[6] & 0x01;
    if (!(t || n || d || (b && view != VIEW_DRIVE))) {
        letter_latched = false;
        return false;
    }
    if (letter_latched) return false;
    letter_latched = true;
    if (!usb_is_drive_mounted()) return true;
    if (view == VIEW_DRIVE) {
        if (t) open_image();
        else if (n) new_disk();
    } else if (view == VIEW_IMAGE) {
        if (d) delete_from_image();
        else if (b && image_writable()) {
            view = VIEW_PICK;
            strcpy(current_path, image_folder);
            reselect[0] = '\0';
            status_msg[0] = '\0';
            reload_directory();
        }
    }
    b_latched = true;
    return true;
}

static void load_selected_file(spectrum_t *spec) {
    if (file_count == 0 || selected_idx >= file_count) return;

    if (view == VIEW_IMAGE) {
        if (is_directory(selected_idx)) enter_image_folder();
        else copy_out();
        return;
    }

    if (is_directory(selected_idx)) {
        // Directory navigation
        if (strcmp(file_name(selected_idx), "..") == 0) {
            // Go to parent directory
            char *last_slash = strrchr(current_path, '/');
            if (last_slash) snprintf(reselect, sizeof(reselect), "%s", last_slash + 1);
            if (last_slash && last_slash != current_path + 2) {
                *last_slash = '\0';
            } else {
                strcpy(current_path, "0:/");
            }
        } else {
            // Append subdirectory (only if the path still fits)
            size_t len = strlen(current_path);
            bool need_slash = (current_path[len - 1] != '/');
            if (len + need_slash + strlen(file_name(selected_idx)) >= sizeof(current_path)) {
                set_status("Túl hosszú útvonal");
                return;
            }
            if (need_slash) {
                strcat(current_path, "/");
            }
            strcat(current_path, file_name(selected_idx));
            reselect[0] = '\0';
        }
        status_msg[0] = '\0';
        reload_directory();
        return;
    }

    if (view == VIEW_PICK) {
        copy_in();
        return;
    }

    strcpy(reselect, file_name(selected_idx));      // the bar comes back here

    char full_path[sizeof(current_path) + MAX_NAME_LEN + 2];
    size_t plen = strlen(current_path);
    snprintf(full_path, sizeof(full_path), "%s%s%s", current_path,
             (plen > 0 && current_path[plen - 1] == '/') ? "" : "/",
             file_name(selected_idx));

    if (is_disk_mode()) {
        // RETURN: disk A: and start; B: only puts the disk into drive B:
        size_t max_size = 0, size = 0;
        uint8_t *dst = NULL;
        const char *err = disk_mode_image_buffer(target_drive, &dst, &max_size);
        if (err) {
            set_status("%s", err);
            return;
        }
        if (!load_file_to_psram(full_path, dst, max_size, &size)) return;
        disk_name[target_drive][0] = '\0';
        err = disk_mode_insert(target_drive, full_path, size);
        if (!err) {
            // cut to the line, not inside a letter
            char *n = disk_name[target_drive];
            snprintf(n, sizeof(disk_name[0]), "%s", file_name(selected_idx));
            size_t l = strlen(n);
            if (l == sizeof(disk_name[0]) - 1) {
                while (l > 0 && ((uint8_t)n[l] & 0xC0) == 0x80) l--;
                n[l] = '\0';
            }
        }
        if (!err && target_drive == 0 && !disk_mode_active) {
            err = disk_mode_start(mode == COMMANDER_MODE_UPM ? HBF_UPM : HBF_VTDOS);
        }
        if (err) {
            set_status("%s", err);
            return;
        }
        if (disk_mode_active) {             // opened by LOCK + ESC
            set_status("Rendben, %s lemez betéve", target_drive ? "B:" : "A:");
            status_good = true;
        } else if (target_drive == 0) {
            set_status("Rendben, a TVC újraindul...");
            show_now();
            sleep_ms(1200);             // (the TVC waits for disk_mode_ready)
            disk_mode_ready = true;
            commander_close();
        } else {
            set_status("Rendben, B: lemez betéve");
            status_good = true;
        }
        return;
    }
    if (mode == COMMANDER_MODE_GAMEBOY) {
        load_gameboy_rom(full_path);
        return;
    }
    if (mode == COMMANDER_MODE_PRIMO || mode == COMMANDER_MODE_HT1080Z) {
        load_tape_or_program(full_path, file_name(selected_idx));
        return;
    }
    if (mode == COMMANDER_MODE_CPC) {
        size_t size = 0;
        const char *err;
        if (has_extension(file_name(selected_idx), ".dsk")) {
            // the disk image stays in PSRAM (tape area: the CPC has no tape here)
            if (!load_file_to_psram(full_path, emu_psram(EMU_PSRAM_TAPE), EMU_PSRAM_TAPE_MAX, &size)) return;
            err = cpc_insert_disk(emu_psram(EMU_PSRAM_TAPE), size);
        } else if (has_extension(file_name(selected_idx), ".cdt")) {
            if (!load_file_to_psram(full_path, emu_psram(EMU_PSRAM_TAPE), EMU_PSRAM_TAPE_MAX, &size)) return;
            err = cpc_insert_tape(emu_psram(EMU_PSRAM_TAPE), size);
        } else {
            if (!load_file_to_psram(full_path, emu_psram(EMU_PSRAM_FILE), EMU_PSRAM_FILE_MAX, &size)) return;
            err = cpc_load_sna(emu_psram(EMU_PSRAM_FILE), size);
        }
        if (err) {
            set_status("%s", err);
            return;
        }
        status_msg[0] = '\0';
        commander_close();
        return;
    }
    if (mode == COMMANDER_MODE_JUPACE) {
        size_t size = 0;
        if (!load_file_to_psram(full_path, emu_psram(EMU_PSRAM_TAPE), EMU_PSRAM_TAPE_MAX, &size)) return;
        const char *err = jupace_insert_tape(emu_psram(EMU_PSRAM_TAPE), size);
        if (err) {
            set_status("%s", err);
            return;
        }
        status_msg[0] = '\0';
        commander_close();
        return;
    }
    if (mode == COMMANDER_MODE_NES) {
        size_t max_size = 0, size = 0;
        cartsave_detach(&cartsave_nes);
        nes_eject();                    // its ROM is overwritten now
        disk_mode_eject();
        uint8_t *dst = nes_rom_buffer(&max_size);
        if (!load_file_to_psram(full_path, dst, max_size, &size)) return;
        const char *err = nes_load_cart(size);
        if (!err) {
            size_t ram_size = 0;
            uint8_t *ram = nes_battery_ram(&ram_size);
            err = cartsave_attach(&cartsave_nes, full_path, ram, ram_size, true);
        }
        if (err) {
            set_status("%s", err);
            return;
        }
        status_msg[0] = '\0';
        commander_close();
        return;
    }
    if (mode == COMMANDER_MODE_SMS || mode == COMMANDER_MODE_GG) {
        size_t size = 0;
        const uint8_t *file = emu_psram(EMU_PSRAM_FILE);
        cartsave_detach(&cartsave_sms);
        sms_eject();                    // its ROM is overwritten now
        if (!load_file_to_psram(full_path, (uint8_t *)file, EMU_PSRAM_FILE_MAX, &size)) return;
        const char *err = sms_load_cart(file, size, mode == COMMANDER_MODE_GG);
        if (!err) {
            size_t ram_size = 0;
            uint8_t *ram = sms_battery_ram(&ram_size);
            err = cartsave_attach(&cartsave_sms, full_path, ram, ram_size, true);
        }
        if (err) {
            set_status("%s", err);
            return;
        }
        status_msg[0] = '\0';
        commander_close();
        return;
    }
    if (mode == COMMANDER_MODE_SG1000 || mode == COMMANDER_MODE_COLECO || mode == COMMANDER_MODE_MSX ||
        mode == COMMANDER_MODE_A2600 || mode == COMMANDER_MODE_ZX81) {
        size_t size = 0;
        const uint8_t *file = emu_psram(EMU_PSRAM_FILE);
        if (!load_file_to_psram(full_path, (uint8_t *)file, EMU_PSRAM_FILE_MAX, &size)) return;
        const char *err = (mode == COMMANDER_MODE_SG1000) ? sg1000_load_cart(file, size)
                        : (mode == COMMANDER_MODE_COLECO) ? coleco_load_cart(file, size)
                        : (mode == COMMANDER_MODE_A2600)  ? a2600_load_cart(file, size)
                        : (mode == COMMANDER_MODE_ZX81)   ? zx81_load(file, size, full_path)
                                                          : msx_load_cart(file, size);
        if (err) {
            set_status("%s", err);
            return;
        }
        status_msg[0] = '\0';
        commander_close();
        return;
    }

    // Spectrum tape (.TAP / .TZX): stays in PSRAM, loads with LOAD ""
    if (has_extension(file_name(selected_idx), ".tap") || has_extension(file_name(selected_idx), ".tzx")) {
        size_t size = 0;
        if (!load_file_to_psram(full_path, emu_psram(EMU_PSRAM_TAPE), EMU_PSRAM_TAPE_MAX, &size)) return;
        const char *err = spectrum_insert_tape(spec, emu_psram(EMU_PSRAM_TAPE), size,
                                               has_extension(file_name(selected_idx), ".tzx"));
        if (err) {
            set_status("%s", err);
            return;
        }
        remember_title(file_name(selected_idx));
        status_msg[0] = '\0';
        commander_close();
        return;
    }

    // Spectrum snapshot (.SNA / .Z80, 48K or 128K): via PSRAM
    size_t fsize = 0;
    const uint8_t *file = emu_psram(EMU_PSRAM_FILE);
    if (!load_file_to_psram(full_path, (uint8_t *)file, EMU_PSRAM_FILE_MAX, &fsize)) return;
    const char *err = spectrum_load_snapshot(spec, file, fsize,
                                             has_extension(file_name(selected_idx), ".sna"));
    if (err) {
        set_status("%s", err);
        return;
    }
    remember_title(file_name(selected_idx));
    status_msg[0] = '\0';
    commander_close();
}

void commander_update(spectrum_t *spec, const uint8_t *tvc_matrix) {
    if (!active) return;

    // Dynamic pendrive detection: auto-reload when drive finishes mounting or list is empty
    static bool was_mounted = false;
    static int retry_wait = 0;      // empty list: look again once a second only
    bool is_mounted = usb_is_drive_mounted();
    if (retry_wait > 0) retry_wait--;
    if (is_mounted && (!was_mounted || (file_count == 0 && retry_wait == 0 && view != VIEW_IMAGE))) {
        was_mounted = true;
        retry_wait = 50;
        reload_directory();
    } else if (!is_mounted && was_mounted) {
        was_mounted = false;
        file_count = 0;
    }

    uint8_t r5 = tvc_matrix[5];
    uint8_t r6 = tvc_matrix[6];
    uint8_t r7 = tvc_matrix[7];
    uint8_t r8 = tvc_matrix[8];

    // TVC LOCK: Row 6, Bit 5 -> Exit commander
    if (r6 & 0x20) {
        if (!lock_latched) {
            lock_latched = true;
            step_back();
            input_cooldown = 12;
            return;
        }
    } else {
        lock_latched = false;
    }

    // TVC ESC: Row 7, Bit 3 -> Exit commander
    if (r7 & 0x08) {
        if (!esc_latched) {
            esc_latched = true;
            step_back();
            input_cooldown = 12;
            return;
        }
    } else {
        esc_latched = false;
    }

    // M (row 7, bit 7): save the running Spectrum
    if ((r7 & 0x80) && mode == COMMANDER_MODE_SPECTRUM) {
        if (!save_latched) {
            save_latched = true;
            quick_save(spec);
            input_cooldown = 12;
            return;
        }
    } else {
        save_latched = false;
    }

    // B (row 6, bit 0): the disk goes to drive B:
    if (is_disk_mode() && disk_letters(tvc_matrix)) {
        input_cooldown = 12;
        return;
    }
    if ((r6 & 0x01) && is_disk_mode() && view == VIEW_DRIVE) {
        if (!b_latched) {
            b_latched = true;
            if (file_count > 0 && selected_idx < file_count && !is_directory(selected_idx)) {
                target_drive = 1;
                load_selected_file(spec);
                target_drive = 0;
            }
            input_cooldown = 12;
            return;
        }
    } else {
        b_latched = false;
    }

    if (input_cooldown > 0) {
        input_cooldown--;
        return;
    }

    if ((r8 | r5 | r7) != 0) delete_asked = -1;

    // UP: TVC Cursor/Joystick Up (Row 8, Bit 1) or '7' (Row 1, Bit 7) or 'W' (Row 2, Bit 2)
    if ((r8 & 0x02) || (tvc_matrix[1] & 0x80) || (tvc_matrix[2] & 0x04)) {
        if (selected_idx > 0) {
            selected_idx--;
            if (selected_idx < scroll_offset) {
                scroll_offset = selected_idx;
            }
            input_cooldown = 8;
        }
    }

    // DOWN: TVC Cursor/Joystick Down (Row 8, Bit 2) or '6' (Row 0, Bit 4) or 'S' (Row 4, Bit 2)
    if ((r8 & 0x04) || (tvc_matrix[0] & 0x10) || (tvc_matrix[4] & 0x04)) {
        if (selected_idx + 1 < file_count) {
            selected_idx++;
            if (selected_idx >= scroll_offset + VISIBLE_FILES) {
                scroll_offset = selected_idx - VISIBLE_FILES + 1;
            }
            input_cooldown = 8;
        }
    }

    // LEFT / RIGHT: page up / down (TVC cursor/joystick row 8: 0x40 left, 0x20 right)
    if (r8 & 0x60) {
        if (r8 & 0x40) selected_idx -= VISIBLE_FILES;
        else selected_idx += VISIBLE_FILES;
        if (selected_idx >= file_count) selected_idx = file_count - 1;
        if (selected_idx < 0) selected_idx = 0;
        if (selected_idx < scroll_offset) scroll_offset = selected_idx;
        if (selected_idx >= scroll_offset + VISIBLE_FILES) scroll_offset = selected_idx - VISIBLE_FILES + 1;
        input_cooldown = 10;
    }

    // RETURN: TVC Return (Row 5, Bit 4), Joystick Fire (Row 8, Bit 3), or Space (Row 7, Bit 5)
    if ((r5 & 0x10) || (r8 & 0x08) || (r7 & 0x20)) {
        load_selected_file(spec);
        input_cooldown = 12;
    }
}

// -----------------------------------------------------------------------------
// Text output: the Spectrum ROM font (ASCII 32..126) plus the Hungarian
// accented letters, built from it at first use. Strings are UTF-8 (the FatFs
// API of this firmware is UTF-8, FF_LFN_UNICODE = 2); they are converted to
// glyph codes: 0x80..0x88 = Á É Í Ó Ö Ő Ú Ü Ű, 0x90..0x98 = á é í ó ö ő ú ü ű
// (as the TVC character set), GLYPH_LINE = horizontal line, GLYPH_DOTS = "…".
// -----------------------------------------------------------------------------
#define GLYPH_LINE 0x01
#define GLYPH_DOTS 0x02
#define TEXT_COLS  30

static uint8_t accent_glyphs[2][9][8];  // [0] capitals, [1] small letters
static bool accent_glyphs_built = false;

static const uint8_t *font_glyph(char c) {
    return &sinclair_48k_rom[0x3D00 + (c - 32) * 8];
}

static void build_accent_glyphs(void) {
    static const char base[9] = { 'a', 'e', 'i', 'o', 'o', 'o', 'u', 'u', 'u' };
    // 0: acute, 1: umlaut, 2: double acute (rows 0 and 1)
    static const uint8_t kind[9] = { 0, 0, 0, 0, 1, 2, 0, 1, 2 };
    static const uint8_t marks[3][2] = { { 0x08, 0x10 }, { 0x24, 0x00 }, { 0x12, 0x24 } };
    for (int i = 0; i < 9; i++) {
        // small letter: the accent over the x-height letter (i: instead of its dot)
        uint8_t *g = accent_glyphs[1][i];
        memcpy(g, font_glyph(base[i]), 8);
        if (base[i] == 'i') g[1] = 0;
        g[0] = marks[kind[i]][0];
        g[1] |= marks[kind[i]][1];

        // capital: the letter (rows 1..6) squeezed to 5 rows (one doubled row
        // dropped) at rows 2..6, the accent at rows 0..1
        const uint8_t *c = font_glyph((char)(base[i] - 32));
        uint8_t rows[6];
        memcpy(rows, c + 1, 6);
        int drop = 5;
        for (int r = 4; r >= 1; r--) {
            if (rows[r] == rows[r + 1] || rows[r] == rows[r - 1]) { drop = r; break; }
        }
        g = accent_glyphs[0][i];
        memset(g, 0, 8);
        for (int r = 0, o = 2; r < 6; r++) {
            if (r != drop) g[o++] = rows[r];
        }
        g[0] = marks[kind[i]][0];
        g[1] = marks[kind[i]][1];
    }
    accent_glyphs_built = true;
}

// UTF-8 -> glyph codes; returns the number of glyphs (at most max)
static int to_glyphs(const char *s, uint8_t *out, int max) {
    static const struct { uint8_t b1, b2, glyph; } map[] = {
        {0xC3, 0x81, 0x80}, {0xC3, 0x89, 0x81}, {0xC3, 0x8D, 0x82}, {0xC3, 0x93, 0x83},
        {0xC3, 0x96, 0x84}, {0xC5, 0x90, 0x85}, {0xC3, 0x9A, 0x86}, {0xC3, 0x9C, 0x87},
        {0xC5, 0xB0, 0x88},
        {0xC3, 0xA1, 0x90}, {0xC3, 0xA9, 0x91}, {0xC3, 0xAD, 0x92}, {0xC3, 0xB3, 0x93},
        {0xC3, 0xB6, 0x94}, {0xC5, 0x91, 0x95}, {0xC3, 0xBA, 0x96}, {0xC3, 0xBC, 0x97},
        {0xC5, 0xB1, 0x98},
    };
    const uint8_t *p = (const uint8_t *)s;
    int n = 0;
    while (*p && n < max) {
        uint8_t c = *p;
        if (c < 0x80) {
            out[n++] = (c >= 32 && c < 127) ? c : '?';
            p++;
            continue;
        }
        int len = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 1;
        uint8_t g = '?';
        if (len == 2 && p[1]) {
            for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
                if (map[i].b1 == c && map[i].b2 == p[1]) { g = map[i].glyph; break; }
            }
        }
        out[n++] = g;
        for (int i = 0; i < len && *p; i++) p++;
    }
    return n;
}

static void draw_glyph(uint8_t *fb, int cx, int cy, uint8_t c, uint8_t fg, uint8_t bg) {
    if (cx < 0 || cx >= 32 || cy < 0 || cy >= 30) return;
    if (!accent_glyphs_built) build_accent_glyphs();

    static const uint8_t line_glyph[8] = { 0, 0, 0, 0xFF, 0, 0, 0, 0 };
    static const uint8_t dots_glyph[8] = { 0, 0, 0, 0, 0, 0, 0x54, 0 };
    const uint8_t *glyph;
    if (c >= 0x80 && c <= 0x88) glyph = accent_glyphs[0][c - 0x80];
    else if (c >= 0x90 && c <= 0x98) glyph = accent_glyphs[1][c - 0x90];
    else if (c == GLYPH_LINE) glyph = line_glyph;
    else if (c == GLYPH_DOTS) glyph = dots_glyph;
    else glyph = font_glyph((c >= 32 && c < 127) ? (char)c : ' ');

    for (int line = 0; line < 8; line++) {
        uint8_t *dst = &fb[(cy * 8 + line) * 128 + cx * 4];
        uint8_t bits = glyph[line];
        dst[0] = (uint8_t)((((bits & 0x80) ? fg : bg) << 4) | ((bits & 0x40) ? fg : bg));
        dst[1] = (uint8_t)((((bits & 0x20) ? fg : bg) << 4) | ((bits & 0x10) ? fg : bg));
        dst[2] = (uint8_t)((((bits & 0x08) ? fg : bg) << 4) | ((bits & 0x04) ? fg : bg));
        dst[3] = (uint8_t)((((bits & 0x02) ? fg : bg) << 4) | ((bits & 0x01) ? fg : bg));
    }
}

// Glyph codes, padded with spaces to width (if width > n)
static void draw_glyphs(uint8_t *fb, int cx, int cy, const uint8_t *g, int n, int width,
                        uint8_t fg, uint8_t bg) {
    int i = 0;
    for (; i < n; i++) draw_glyph(fb, cx + i, cy, g[i], fg, bg);
    for (; i < width; i++) draw_glyph(fb, cx + i, cy, ' ', fg, bg);
}

// UTF-8 text, cut / padded to width
static int draw_text(uint8_t *fb, int cx, int cy, const char *s, int width, uint8_t fg, uint8_t bg) {
    uint8_t g[TEXT_COLS + 2];
    int n = to_glyphs(s, g, width);
    draw_glyphs(fb, cx, cy, g, n, width, fg, bg);
    return n;
}

static void draw_line(uint8_t *fb, int cy, uint8_t fg, uint8_t bg) {
    for (int i = 0; i < TEXT_COLS; i++) draw_glyph(fb, 1 + i, cy, GLYPH_LINE, fg, bg);
}

// Overlay colours (4 bpp, IRGB)
#define C_BG      1    // blue
#define C_FRAME   11   // light cyan
#define C_TITLE   14   // yellow
#define C_TEXT    15   // white
#define C_DIM     7    // grey
#define C_ERROR   12   // light red
#define C_SEL_BG  11
#define C_SEL_FG  0

#define NAME_COLS 23   // file name column (the extension has its own)
#define LIST_ROW  4

// One list row: "> name............ EXT"
static void draw_entry(uint8_t *fb, int row, int idx) {
    bool sel = (idx == selected_idx);
    bool dir = is_directory(idx);
    uint8_t bg = sel ? C_SEL_BG : C_BG;
    uint8_t fg = sel ? C_SEL_FG : (dir ? C_TITLE : C_TEXT);
    uint8_t fg_ext = sel ? C_SEL_FG : C_DIM;

    uint8_t g[MAX_NAME_LEN];
    int n = to_glyphs(file_name(idx), g, MAX_NAME_LEN);
    const char *ext = "";
    char ext_buf[5];
    if (strcmp(file_name(idx), "..") == 0) {
        n = to_glyphs("..  (feljebb)", g, MAX_NAME_LEN);
    } else if (dir) {
        ext = "DIR";
    } else {
        // the extension (after the last '.') goes to its own column
        int dot = -1;
        for (int i = n - 1; i > 0; i--) if (g[i] == '.') { dot = i; break; }
        if (dot > 0 && n - dot - 1 <= 4) {
            int k = 0;
            for (int i = dot + 1; i < n; i++) {
                uint8_t c = g[i];
                ext_buf[k++] = (char)((c >= 'a' && c <= 'z') ? c - 32 : c);
            }
            ext_buf[k] = '\0';
            ext = ext_buf;
            n = dot;
        }
    }
    if (n > NAME_COLS) {                // too long: cut with "…"
        n = NAME_COLS;
        g[NAME_COLS - 1] = GLYPH_DOTS;
    }

    draw_glyph(fb, 1, row, sel ? '>' : ' ', fg, bg);
    draw_glyph(fb, 2, row, ' ', fg, bg);
    draw_glyphs(fb, 3, row, g, n, NAME_COLS, fg, bg);
    draw_glyph(fb, 3 + NAME_COLS, row, ' ', fg, bg);
    draw_text(fb, 4 + NAME_COLS, row, ext, TEXT_COLS - 3 - NAME_COLS, fg_ext, bg);
}

void commander_render(uint8_t *fb) {
    if (!active) return;
    char buf[160];

    // Title bar (row 1)
    if (view == VIEW_IMAGE) snprintf(buf, sizeof(buf), "LEMEZKÉP TARTALMA");
    else if (view == VIEW_PICK) snprintf(buf, sizeof(buf), "MIT MÁSOLJAK A LEMEZRE?");
    else snprintf(buf, sizeof(buf), "USB COMMANDER - %s", mode_info[mode].title);
    uint8_t title[TEXT_COLS];
    int len = to_glyphs(buf, title, TEXT_COLS);
    int pad = (TEXT_COLS - len) / 2;
    if (pad < 0) pad = 0;
    for (int i = 0; i < pad; i++) draw_glyph(fb, 1 + i, 1, ' ', C_SEL_FG, C_TITLE);
    draw_text(fb, 1 + pad, 1, buf, TEXT_COLS - pad, C_SEL_FG, C_TITLE);

    // Folder (row 2): the end of the path if it is too long
    const char *path = view == VIEW_IMAGE ? image_title : current_path;
    if (path[0] == '0' && path[1] == ':') path += 2;
    uint8_t g[TEXT_COLS + 2];
    draw_text(fb, 1, 2, view == VIEW_IMAGE ? "Lemez: " : "Mappa: ", 7, C_FRAME, C_BG);
    uint8_t pg[128];
    int pn = to_glyphs(path, pg, sizeof(pg));
    int room = TEXT_COLS - 7;
    if (pn > room) {
        g[0] = GLYPH_DOTS;
        memcpy(g + 1, pg + pn - (room - 1), (size_t)(room - 1));
        draw_glyphs(fb, 8, 2, g, room, room, C_TEXT, C_BG);
    } else {
        draw_glyphs(fb, 8, 2, pg, pn, room, C_TEXT, C_BG);
    }
    draw_line(fb, 3, C_FRAME, C_BG);

    // File list (rows 4..19)
    for (int i = 0; i < VISIBLE_FILES; i++) {
        int row = LIST_ROW + i;
        int idx = scroll_offset + i;
        if (i == 0 && !usb_is_drive_mounted()) {
            draw_text(fb, 1, row, " Nincs pendrive csatlakoztatva", TEXT_COLS, C_ERROR, C_BG);
        } else if (i == 0 && file_count == 0) {
            draw_text(fb, 1, row, view == VIEW_IMAGE ? "  Üres lemez" : "  Nincs betölthető fájl", TEXT_COLS, C_TEXT, C_BG);
        } else if (usb_is_drive_mounted() && idx < file_count) {
            draw_entry(fb, row, idx);
        } else {
            draw_text(fb, 1, row, "", TEXT_COLS, C_TEXT, C_BG);
        }
    }
    draw_line(fb, LIST_ROW + VISIBLE_FILES, C_FRAME, C_BG);

    // Info (row 21): position / count, the loadable file types
    int row = LIST_ROW + VISIBLE_FILES + 1;
    if (file_count > 0 && usb_is_drive_mounted()) snprintf(buf, sizeof(buf), "%d/%d%s", selected_idx + 1, file_count,
                                 file_count >= MAX_FILES ? "+" : "");
    else buf[0] = '\0';
    char free_text[24];
    const char *exts = view == VIEW_PICK ? "" : mode_info[mode].exts;
    if (view == VIEW_IMAGE) {
        snprintf(free_text, sizeof(free_text), "%u kB szabad", (unsigned)(image_fs_free(&image_fs) / 1024));
        exts = free_text;
    }
    int ext_len = (int)strlen(exts);
    int n = draw_text(fb, 1, row, buf, TEXT_COLS - ext_len - 1, C_DIM, C_BG);
    (void)n;
    draw_text(fb, 1 + TEXT_COLS - ext_len - 1, row, " ", 1, C_DIM, C_BG);
    draw_text(fb, 1 + TEXT_COLS - ext_len, row, exts, ext_len, C_DIM, C_BG);

    // Help (rows 22..24); row 25 is the status line: the last error or message
    const char *help[3] = { "FEL/LE: lép   BAL/JOBB: lapoz", "RETURN/TŰZ: betölt ESC: vissza",
                            mode == COMMANDER_MODE_SPECTRUM ? "M: játékállás mentése (.SNA)" : "" };
    char b_line[48];
    if (view == VIEW_IMAGE) {
        help[0] = "RETURN: másolás a pendrive-ra";
        help[1] = "B: fájl a lemezre   D: törlés";
        help[2] = "ESC: vissza";
    } else if (view == VIEW_PICK) {
        help[0] = "RETURN: másolás a lemezre";
        help[1] = "";
        help[2] = "ESC: mégsem";
    } else if (is_disk_mode()) {
        help[0] = disk_mode_active ? "RETURN: A:-ba   B: B:-be" : "RETURN: A:-ba, indít  B: B:-be";
        help[1] = "T: tartalom   N: új lemez";
        help[2] = disk_mode_active ? "ESC: vissza" : "ALT+ESC: menü";
        if (disk_mode_has_disk(1)) {
            snprintf(b_line, sizeof(b_line), "B: %s", disk_name[1]);
            help[2] = b_line;
        }
    }
    for (int i = 0; i < 3; i++) draw_text(fb, 1, row + 1 + i, help[i], TEXT_COLS, C_FRAME, C_BG);
    draw_status(fb);
    shown_fb = fb;                      // (main.c shows it at once)
}

static void draw_status(uint8_t *fb) {
    draw_text(fb, 1, LIST_ROW + VISIBLE_FILES + 5, status_msg, TEXT_COLS, status_good ? C_TITLE : C_ERROR, C_BG);
}
