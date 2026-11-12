#include "commander.h"
#include "usb_host.h"
#include "ff.h"
#include "spectrum.h"
#include <string.h>
#include <stdio.h>

extern const uint8_t sinclair_48k_rom[];

#define MAX_FILES 128
#define VISIBLE_FILES 14

static bool active = false;
static char current_path[128] = "0:/";
static char file_names[MAX_FILES][32];
static bool is_directory[MAX_FILES];
static int file_count = 0;
static int selected_idx = 0;
static int scroll_offset = 0;

static int input_cooldown = 0;
static bool lock_latched = false;
static bool esc_latched = false;

// Snapshot load buffer (48K SNA)
static uint8_t sna_buffer[49179];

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
        strncpy(file_names[file_count], "..", 31);
        is_directory[file_count] = true;
        file_count++;
    }

    // First pass: list directories
    while (file_count < MAX_FILES) {
        res = f_readdir(&dir, &fno);
        if (res != FR_OK || fno.fname[0] == 0) break;
        if (fno.fname[0] == '.') continue;

        if (fno.fattrib & AM_DIR) {
            strncpy(file_names[file_count], fno.fname, 31);
            file_names[file_count][31] = '\0';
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

        if (!(fno.fattrib & AM_DIR)) {
            if (has_extension(fno.fname, ".sna") || has_extension(fno.fname, ".z80")) {
                strncpy(file_names[file_count], fno.fname, 31);
                file_names[file_count][31] = '\0';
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
    reload_directory();
}

void commander_close(void) {
    active = false;
}

void commander_toggle(void) {
    if (active) commander_close();
    else commander_open();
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
            // Append subdirectory
            size_t len = strlen(current_path);
            if (current_path[len - 1] != '/') {
                strcat(current_path, "/");
            }
            strcat(current_path, file_names[selected_idx]);
        }
        reload_directory();
        return;
    }

    // Load Snapshot (.SNA)
    char full_path[160];
    snprintf(full_path, sizeof(full_path), "%s/%s", current_path, file_names[selected_idx]);

    FIL fil;
    FRESULT res = f_open(&fil, full_path, FA_READ);
    if (res == FR_OK) {
        UINT bytes_read = 0;
        f_read(&fil, sna_buffer, sizeof(sna_buffer), &bytes_read);
        f_close(&fil);

        if (bytes_read >= 49179) {
            spectrum_load_sna(spec, sna_buffer, bytes_read);
            commander_close();
        }
    }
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
    uint8_t r7 = tvc_matrix[7];
    uint8_t r8 = tvc_matrix[8];

    // TVC LOCK: Row 7, Bit 4 -> Exit commander
    if (r7 & 0x10) {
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

    // UP: TVC Cursor/Joystick Up (Row 8, Bit 1) or '7' (Row 1, Bit 7) or 'W' (Row 1, Bit 2)
    if ((r8 & 0x02) || (tvc_matrix[1] & 0x80) || (tvc_matrix[1] & 0x04)) {
        if (selected_idx > 0) {
            selected_idx--;
            if (selected_idx < scroll_offset) {
                scroll_offset = selected_idx;
            }
            input_cooldown = 8;
        }
    }

    // DOWN: TVC Cursor/Joystick Down (Row 8, Bit 2) or '6' (Row 0, Bit 4) or 'S' (Row 2, Bit 2)
    if ((r8 & 0x04) || (tvc_matrix[0] & 0x10) || (tvc_matrix[2] & 0x04)) {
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
    draw_string(fb, 1, 1, "+--- USB COMMANDER (PENDRIVE) ---+", c_title, c_bg, 30);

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
        draw_string(fb, 1, 4, "  A mappa ures (.SNA/.Z80)       ", c_text, c_bg, 30);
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
}
