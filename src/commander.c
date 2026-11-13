#include "commander.h"
#include "usb_host.h"
#include "ff.h"
#include "spectrum.h"
#include "gameboy.h"
#include "emu_mem.h"
#include "primo/primo.h"
#include "ht1080z/ht1080z.h"
#include "sg1000/sg1000.h"
#include "coleco/coleco.h"
#include "msx/msx.h"
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

extern const uint8_t sinclair_48k_rom[];

#define MAX_FILES 128
#define VISIBLE_FILES 14

static bool active = false;
static char current_path[128] = "0:/";
// Full (long) file names: a name cut to the display width can't be opened.
#define MAX_NAME_LEN 96
static char file_names[MAX_FILES][MAX_NAME_LEN];
static bool is_directory[MAX_FILES];
static int file_count = 0;
static int selected_idx = 0;
static int scroll_offset = 0;

static int input_cooldown = 0;
static bool lock_latched = false;
static bool esc_latched = false;

// Last load error (shown under the file list), empty if none
static char status_msg[32] = "";

// What the Commander loads: Spectrum snapshots or Game Boy ROMs.
// Each mode remembers its own folder.
static int mode = COMMANDER_MODE_SPECTRUM;
static char saved_path[COMMANDER_MODE_COUNT][128] = { "0:/", "0:/", "0:/", "0:/", "0:/", "0:/", "0:/" };

static bool has_extension(const char *name, const char *ext);

static bool is_listed_file(const char *name) {
    if (mode == COMMANDER_MODE_GAMEBOY) {
        return has_extension(name, ".gb") || has_extension(name, ".gbc");
    }
    if (mode == COMMANDER_MODE_PRIMO) {
        return has_extension(name, ".ptp") || has_extension(name, ".pri") || has_extension(name, ".pp");
    }
    if (mode == COMMANDER_MODE_HT1080Z) {
        return has_extension(name, ".cas") || has_extension(name, ".cmd");
    }
    if (mode == COMMANDER_MODE_SG1000) {
        return has_extension(name, ".sg");
    }
    if (mode == COMMANDER_MODE_COLECO) {
        return has_extension(name, ".col");
    }
    if (mode == COMMANDER_MODE_MSX) {
        return has_extension(name, ".rom") || has_extension(name, ".mx1");
    }
    return has_extension(name, ".sna") || has_extension(name, ".z80");
}

static void set_status(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(status_msg, sizeof(status_msg), fmt, ap);
    va_end(ap);
}

// Bounce buffer for copying files from the pendrive into PSRAM: every file
// (snapshot, ROM, tape, program) is loaded into PSRAM first (emu_mem.h)
#define BOUNCE_SIZE 4096
static uint8_t sna_buffer[BOUNCE_SIZE];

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

static void reload_directory(void) {
    file_count = 0;
    selected_idx = 0;
    scroll_offset = 0;

    if (!usb_is_drive_mounted()) {
        return;
    }

    DIR dir;
    FILINFO fno;
    FRESULT res = f_opendir(&dir, current_path);
    if (res != FR_OK) {
        return;
    }

    // Add parent directory option if not at root
    if (strcmp(current_path, "0:/") != 0 && strcmp(current_path, "0:") != 0) {
        strcpy(file_names[file_count], "..");
        is_directory[file_count] = true;
        file_count++;
    }

    // First pass: list directories
    while (file_count < MAX_FILES) {
        res = f_readdir(&dir, &fno);
        if (res != FR_OK || fno.fname[0] == 0) break;
        if (fno.fname[0] == '.') continue;
        if (fno.fattrib & (AM_HID | AM_SYS)) continue;   // e.g. "System Volume Information"
        if (strlen(fno.fname) >= MAX_NAME_LEN) continue; // could not be opened again

        if (fno.fattrib & AM_DIR) {
            strcpy(file_names[file_count], fno.fname);
            is_directory[file_count] = true;
            file_count++;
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
                strcpy(file_names[file_count], fno.fname);
                is_directory[file_count] = false;
                file_count++;
            }
        }
    }

    f_closedir(&dir);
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
    lock_latched = true;
    esc_latched = true;
    status_msg[0] = '\0';
    reload_directory();
}

void commander_close(void) {
    active = false;
}

void commander_open_mode(int new_mode) {
    if (new_mode < 0 || new_mode >= COMMANDER_MODE_COUNT) return;
    if (new_mode != mode) {
        strcpy(saved_path[mode], current_path);
        mode = new_mode;
        strcpy(current_path, saved_path[mode]);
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
        set_status("Nincs PSRAM a kartyan");
        return false;
    }

    FIL fil;
    FRESULT res = f_open(&fil, path, FA_READ);
    if (res != FR_OK) {
        set_status("Nem nyithato meg (%d)", (int)res);
        return false;
    }
    FSIZE_t fsize = f_size(&fil);
    if (fsize > max_size) {
        f_close(&fil);
        set_status("Tul nagy fajl");
        return false;
    }

    // Through a RAM bounce buffer: USB/FatFS should not DMA into PSRAM
    size_t done = 0;
    while (done < fsize) {
        UINT chunk = (UINT)((fsize - done) < sizeof(sna_buffer) ? (fsize - done) : sizeof(sna_buffer));
        UINT bytes_read = 0;
        res = f_read(&fil, sna_buffer, chunk, &bytes_read);
        if (res != FR_OK || bytes_read != chunk) {
            f_close(&fil);
            set_status("Olvasasi hiba (%d)", (int)res);
            return false;
        }
        memcpy(dst + done, sna_buffer, bytes_read);
        done += bytes_read;
    }
    f_close(&fil);
    *out_size = (size_t)fsize;
    return true;
}

// Copy a Game Boy ROM from the pendrive into PSRAM and start it.
static void load_gameboy_rom(const char *path) {
    size_t max_size = 0, size = 0;
    uint8_t *dst = gameboy_rom_buffer(&max_size);
    if (!load_file_to_psram(path, dst, max_size, &size)) return;

    const char *err = gameboy_start(size);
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

static void load_selected_file(spectrum_t *spec) {
    if (file_count == 0 || selected_idx >= file_count) return;

    if (is_directory[selected_idx]) {
        // Directory navigation
        if (strcmp(file_names[selected_idx], "..") == 0) {
            // Go to parent directory
            char *last_slash = strrchr(current_path, '/');
            if (last_slash && last_slash != current_path + 2) {
                *last_slash = '\0';
            } else {
                strcpy(current_path, "0:/");
            }
        } else {
            // Append subdirectory (only if the path still fits)
            size_t len = strlen(current_path);
            bool need_slash = (current_path[len - 1] != '/');
            if (len + need_slash + strlen(file_names[selected_idx]) >= sizeof(current_path)) {
                set_status("Tul hosszu utvonal");
                return;
            }
            if (need_slash) {
                strcat(current_path, "/");
            }
            strcat(current_path, file_names[selected_idx]);
        }
        status_msg[0] = '\0';
        reload_directory();
        return;
    }

    // Load snapshot (.SNA = 48K snapshot, .Z80 = v1/v2/v3 48K snapshot)
    char full_path[sizeof(current_path) + MAX_NAME_LEN + 2];
    size_t plen = strlen(current_path);
    snprintf(full_path, sizeof(full_path), "%s%s%s", current_path,
             (plen > 0 && current_path[plen - 1] == '/') ? "" : "/",
             file_names[selected_idx]);

    if (mode == COMMANDER_MODE_GAMEBOY) {
        load_gameboy_rom(full_path);
        return;
    }
    if (mode == COMMANDER_MODE_PRIMO || mode == COMMANDER_MODE_HT1080Z) {
        load_tape_or_program(full_path, file_names[selected_idx]);
        return;
    }
    if (mode == COMMANDER_MODE_SG1000 || mode == COMMANDER_MODE_COLECO || mode == COMMANDER_MODE_MSX) {
        size_t size = 0;
        const uint8_t *file = emu_psram(EMU_PSRAM_FILE);
        if (!load_file_to_psram(full_path, (uint8_t *)file, EMU_PSRAM_FILE_MAX, &size)) return;
        const char *err = (mode == COMMANDER_MODE_SG1000) ? sg1000_load_cart(file, size)
                        : (mode == COMMANDER_MODE_COLECO) ? coleco_load_cart(file, size)
                                                          : msx_load_cart(file, size);
        if (err) {
            set_status("%s", err);
            return;
        }
        status_msg[0] = '\0';
        commander_close();
        return;
    }

    // Spectrum snapshot (.SNA / .Z80, 48K or 128K): via PSRAM
    size_t fsize = 0;
    const uint8_t *file = emu_psram(EMU_PSRAM_FILE);
    if (!load_file_to_psram(full_path, (uint8_t *)file, EMU_PSRAM_FILE_MAX, &fsize)) return;
    const char *err = spectrum_load_snapshot(spec, file, fsize,
                                             has_extension(file_names[selected_idx], ".sna"));
    if (err) {
        set_status("%s", err);
        return;
    }
    status_msg[0] = '\0';
    commander_close();
}

void commander_update(spectrum_t *spec, const uint8_t *tvc_matrix) {
    if (!active) return;

    // Dynamic pendrive detection: auto-reload when drive finishes mounting or list is empty
    static bool was_mounted = false;
    bool is_mounted = usb_is_drive_mounted();
    if (is_mounted && (!was_mounted || file_count == 0)) {
        was_mounted = true;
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
            commander_close();
            return;
        }
    } else {
        lock_latched = false;
    }

    // TVC ESC: Row 7, Bit 3 -> Exit commander
    if (r7 & 0x08) {
        if (!esc_latched) {
            esc_latched = true;
            commander_close();
            return;
        }
    } else {
        esc_latched = false;
    }

    if (input_cooldown > 0) {
        input_cooldown--;
        return;
    }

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

    // ENTER: TVC Return (Row 5, Bit 4), Joystick Fire (Row 8, Bit 3), or Space (Row 7, Bit 5)
    if ((r5 & 0x10) || (r8 & 0x08) || (r7 & 0x20)) {
        load_selected_file(spec);
        input_cooldown = 12;
    }
}

static inline void draw_char(uint8_t *fb, int cx, int cy, char c, uint8_t fg, uint8_t bg) {
    if (cx < 0 || cx >= 32 || cy < 0 || cy >= 30) return;
    if (c < 32 || c > 126) c = ' ';

    const uint8_t *glyph = &sinclair_48k_rom[0x3D00 + (c - 32) * 8];

    for (int line = 0; line < 8; line++) {
        int y = cy * 8 + line;
        if (y >= 240) break;
        uint8_t *dst = &fb[y * 128 + cx * 4];
        uint8_t bits = glyph[line];

        dst[0] = (uint8_t)((((bits & 0x80) ? fg : bg) << 4) | ((bits & 0x40) ? fg : bg));
        dst[1] = (uint8_t)((((bits & 0x20) ? fg : bg) << 4) | ((bits & 0x10) ? fg : bg));
        dst[2] = (uint8_t)((((bits & 0x08) ? fg : bg) << 4) | ((bits & 0x04) ? fg : bg));
        dst[3] = (uint8_t)((((bits & 0x02) ? fg : bg) << 4) | ((bits & 0x01) ? fg : bg));
    }
}

static void draw_string(uint8_t *fb, int cx, int cy, const char *str, uint8_t fg, uint8_t bg, int max_len) {
    int i = 0;
    while (str[i] != '\0' && (max_len <= 0 || i < max_len)) {
        draw_char(fb, cx + i, cy, str[i], fg, bg);
        i++;
    }
    while (max_len > 0 && i < max_len) {
        draw_char(fb, cx + i, cy, ' ', fg, bg);
        i++;
    }
}

void commander_render(uint8_t *fb) {
    if (!active) return;

    // Palette:
    // BG = 1 (Blue), Frame = 11 (Light Cyan), Text = 15 (White)
    // Select BG = 11 (Cyan), Select Text = 0 (Black)
    const uint8_t c_bg = 1;
    const uint8_t c_frame = 11;
    const uint8_t c_title = 14; // Yellow
    const uint8_t c_text = 15;  // White

    // Top border line (row 1)
    static const char *const titles[COMMANDER_MODE_COUNT] = {
        "+--- USB COMMANDER (PENDRIVE) ---+",
        "+--- USB COMMANDER (GAME BOY) ---+",
        "+--- USB COMMANDER (PRIMO) ------+",
        "+--- USB COMMANDER (HT-1080Z) ---+",
        "+--- USB COMMANDER (SG-1000) ----+",
        "+--- USB COMMANDER (COLECO) -----+",
        "+--- USB COMMANDER (MSX1) -------+",
    };
    static const char *const empty_msgs[COMMANDER_MODE_COUNT] = {
        "  A mappa ures (.SNA/.Z80)       ",
        "  A mappa ures (.GB/.GBC)        ",
        "  A mappa ures (.PTP/.PRI/.PP)   ",
        "  A mappa ures (.CAS/.CMD)       ",
        "  A mappa ures (.SG)             ",
        "  A mappa ures (.COL)            ",
        "  A mappa ures (.ROM/.MX1)       ",
    };
    draw_string(fb, 1, 1, titles[mode], c_title, c_bg, 30);

    // Path row (row 2)
    char path_buf[32];
    snprintf(path_buf, sizeof(path_buf), "Mappa: %-22.22s", current_path);
    draw_string(fb, 1, 2, path_buf, c_frame, c_bg, 30);

    // Separator line (row 3)
    draw_string(fb, 1, 3, "+--------------------------------+", c_frame, c_bg, 30);

    // File list rows (rows 4 to 17 = 14 visible files)
    if (!usb_is_drive_mounted()) {
        draw_string(fb, 1, 4, "  Nincs USB pendrive csatlakozva ", 12, c_bg, 30);
        for (int r = 5; r <= 17; r++) {
            draw_string(fb, 1, r, "", c_text, c_bg, 30);
        }
    } else if (file_count == 0) {
        draw_string(fb, 1, 4, empty_msgs[mode], c_text, c_bg, 30);
        for (int r = 5; r <= 17; r++) {
            draw_string(fb, 1, r, "", c_text, c_bg, 30);
        }
    } else {
        for (int i = 0; i < VISIBLE_FILES; i++) {
            int file_idx = scroll_offset + i;
            int row = 4 + i;
            if (file_idx < file_count) {
                bool is_sel = (file_idx == selected_idx);
                uint8_t fg = is_sel ? 0 : (is_directory[file_idx] ? 14 : c_text);
                uint8_t bg = is_sel ? 11 : c_bg;

                char line[32];
                if (is_directory[file_idx]) {
                    snprintf(line, sizeof(line), " %c [%-24.24s] ", is_sel ? '>' : ' ', file_names[file_idx]);
                } else {
                    snprintf(line, sizeof(line), " %c  %-25.25s ", is_sel ? '>' : ' ', file_names[file_idx]);
                }
                draw_string(fb, 1, row, line, fg, bg, 30);
            } else {
                draw_string(fb, 1, row, "", c_text, c_bg, 30);
            }
        }
    }

    // Bottom border line (row 18)
    draw_string(fb, 1, 18, "+--------------------------------+", c_frame, c_bg, 30);

    // Help Footer (rows 19 & 20)
    draw_string(fb, 1, 19, " [JOY/NYIL]:Valaszt [ENTER]:Tolt ", c_title, c_bg, 30);
    draw_string(fb, 1, 20, " [LOCK / ESC]: Vissza a jatekhoz ", c_frame, c_bg, 30);

    // Status line (row 21): last load error, if any (light red)
    draw_string(fb, 1, 21, status_msg, 12, c_bg, 30);
}
