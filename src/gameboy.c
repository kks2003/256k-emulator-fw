#include "gameboy.h"
#include "commander.h"
#include "../orig-fw/tvc256kpp/psram.h" // PSRAM driver of the original firmware (GPL-3.0-or-later)

#include <string.h>
#include "pico/stdlib.h"

// Peanut-GB configuration (single-header library, implementation here)
#define ENABLE_SOUND 0
#define ENABLE_LCD 1
#include "peanut_gb.h"

// PSRAM layout
#define GB_ROM_OFFSET      0x000000u
#define GB_ROM_MAX_SIZE    (6u << 20)  // 6 MB (largest DMG carts are 4 MB)
#define GB_CART_RAM_OFFSET (7u << 20)
#define GB_CART_RAM_MAX    (128u << 10)

// Screen placement in the 256x240 overlay (4 bpp, 2 pixels per byte)
#define GB_LCD_W  160
#define GB_LCD_H  144
#define FB_STRIDE 128
#define GB_X0     ((256 - GB_LCD_W) / 2) // 48 px
#define GB_Y0     ((240 - GB_LCD_H) / 2) // 48 lines

// TVC overlay colours (irgb): white, light grey, dark grey, black
static const uint8_t gb_shade_to_tvc[4] = { 15, 7, 8, 0 };
#define GB_BORDER_COLOUR 0

static struct gb_s gb;
static bool psram_ok = false;
static bool rom_loaded = false;
static uint8_t *rom;       // cached XIP alias of the PSRAM
static uint8_t *cart_ram;
static size_t cart_ram_size;
static uint8_t *draw_fb;   // framebuffer of the frame being emulated
static int frame_acc = 0;  // 50 Hz -> 59.73 Hz frame pacing
static bool lock_latched = true;

// -----------------------------------------------------------------------------
// Peanut-GB callbacks (hot paths: they run from RAM in this copy_to_ram build)
// -----------------------------------------------------------------------------
static uint8_t gb_rom_read(struct gb_s *g, const uint_fast32_t addr) {
    (void)g;
    return rom[addr];
}

static uint8_t gb_cart_ram_read(struct gb_s *g, const uint_fast32_t addr) {
    (void)g;
    return (addr < cart_ram_size) ? cart_ram[addr] : 0xFF;
}

static void gb_cart_ram_write(struct gb_s *g, const uint_fast32_t addr, const uint8_t val) {
    (void)g;
    if (addr < cart_ram_size) cart_ram[addr] = val;
}

static void gb_error(struct gb_s *g, const enum gb_error_e err, const uint16_t addr) {
    (void)g; (void)err; (void)addr;
    // Invalid opcode / read: stop this ROM and let the user pick another one
    rom_loaded = false;
}

static void gb_lcd_draw_line(struct gb_s *g, const uint8_t *pixels, const uint_fast8_t line) {
    (void)g;
    if (!draw_fb || line >= GB_LCD_H) return;
    uint8_t *dst = draw_fb + (GB_Y0 + line) * FB_STRIDE + GB_X0 / 2;
    for (int x = 0; x < GB_LCD_W; x += 2) {
        uint8_t p0 = gb_shade_to_tvc[pixels[x] & 3];
        uint8_t p1 = gb_shade_to_tvc[pixels[x + 1] & 3];
        *dst++ = (uint8_t)((p0 << 4) | p1);
    }
}

// -----------------------------------------------------------------------------
bool gameboy_init_hw(void) {
    psram_ok = (psram_setup() == 0) && (psram_size() >= GB_CART_RAM_OFFSET + GB_CART_RAM_MAX);
    rom = (uint8_t *)(PSRAM_BASE + GB_ROM_OFFSET);
    cart_ram = (uint8_t *)(PSRAM_BASE + GB_CART_RAM_OFFSET);
    return psram_ok;
}

bool gameboy_psram_ok(void) {
    return psram_ok;
}

uint8_t *gameboy_rom_buffer(size_t *max_size) {
    if (max_size) *max_size = psram_ok ? GB_ROM_MAX_SIZE : 0;
    return psram_ok ? rom : NULL;
}

bool gameboy_has_rom(void) {
    return rom_loaded;
}

const char *gameboy_start(size_t rom_size) {
    rom_loaded = false;
    if (!psram_ok) return "Nincs PSRAM a kartyan";
    if (rom_size < 0x150) return "Hibas GB ROM (rovid)";

    cart_ram_size = 0;
    enum gb_init_error_e err = gb_init(&gb, gb_rom_read, gb_cart_ram_read,
                                       gb_cart_ram_write, gb_error, NULL);
    switch (err) {
        case GB_INIT_NO_ERROR: break;
        case GB_INIT_CARTRIDGE_UNSUPPORTED: return "Nem tamogatott cartridge";
        case GB_INIT_INVALID_CHECKSUM: return "Hibas GB ROM (checksum)";
        default: return "GB inditasi hiba";
    }

    size_t save_size = 0;
    if (gb_get_save_size_s(&gb, &save_size) != 0 || save_size > GB_CART_RAM_MAX) {
        return "Tul nagy cartridge RAM";
    }
    cart_ram_size = save_size;
    memset(cart_ram, 0xFF, cart_ram_size);

    gb_init_lcd(&gb, gb_lcd_draw_line);
    gb.direct.joypad = 0xFF; // all released (active low)
    frame_acc = 0;
    lock_latched = true;     // the key that started us may still be held
    rom_loaded = true;
    return NULL;
}

void gameboy_draw_border(uint8_t *fb) {
    memset(fb, (GB_BORDER_COLOUR << 4) | GB_BORDER_COLOUR, 240 * FB_STRIDE);
}

static void update_joypad(const uint8_t *m) {
    uint8_t r2 = m[2], r5 = m[5], r6 = m[6], r7 = m[7];
    uint8_t joy = m[8] | m[9]; // built-in / external joystick rows
    uint8_t pressed = 0;

    if (joy & 0x02) pressed |= JOYPAD_UP;
    if (joy & 0x04) pressed |= JOYPAD_DOWN;
    if (joy & 0x40) pressed |= JOYPAD_LEFT;
    if (joy & 0x20) pressed |= JOYPAD_RIGHT;
    if ((joy & 0x08) || (r5 & 0x40) || (r6 & 0x04)) pressed |= JOYPAD_A;      // FIRE, É, X
    if ((joy & 0x10) || (r5 & 0x08) || (r2 & 0x10)) pressed |= JOYPAD_B;      // ACC, Á, Z
    if (r5 & 0x10) pressed |= JOYPAD_START;                                   // RETURN
    if ((r7 & 0x20) || (r5 & 0x20)) pressed |= JOYPAD_SELECT;                 // SPACE, Ű

    gb.direct.joypad = (uint8_t)~pressed; // active low
}

void gameboy_run_tvc_frame(uint8_t *fb, const uint8_t *tvc_matrix) {
    // LOCK (row 6, bit 5): ROM selector
    if (tvc_matrix[6] & 0x20) {
        if (!lock_latched) {
            lock_latched = true;
            commander_open_mode(COMMANDER_MODE_GAMEBOY);
            return;
        }
    } else {
        lock_latched = false;
    }

    if (!rom_loaded) {
        commander_open_mode(COMMANDER_MODE_GAMEBOY);
        return;
    }

    update_joypad(tvc_matrix);

    // The Game Boy runs at 59.73 Hz, the TVC at 50 Hz: 1 or 2 GB frames per
    // TVC frame. Every GB frame is drawn; the last one is shown.
    draw_fb = fb;
    frame_acc += 5973;
    int frames = 0;
    while (frame_acc >= 5000 && frames < 2 && rom_loaded) {
        frame_acc -= 5000;
        gb_run_frame(&gb);
        frames++;
    }
    if (frame_acc > 5000) frame_acc = 0; // fell behind: don't try to catch up
}
