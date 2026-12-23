#include "gameboy.h"
#include "commander.h"
#include "cartsave.h"
#include "emu_mem.h"

#include <string.h>
#include "pico/stdlib.h"

// Peanut-GB configuration (single-header library, implementation here)
// Sound: minigb_apu (44.1 kHz, signed 16-bit stereo; set for this file and
// minigb_apu.c in CMakeLists.txt)
#include "minigb_apu.h"
static struct minigb_apu_ctx apu;
static uint8_t audio_read(const uint16_t addr) { return minigb_apu_audio_read(&apu, addr); }
static void audio_write(const uint16_t addr, const uint8_t val) { minigb_apu_audio_write(&apu, addr, val); }

#define ENABLE_SOUND 1
#define ENABLE_LCD 1
#include "peanut_gb.h"

// Every Game Boy frame (59.73 Hz) yields AUDIO_SAMPLES (738) samples, every
// TVC frame (50 Hz) plays 882: a small FIFO evens it out.
#define TVC_AUDIO_SAMPLES 882
#define AUDIO_FIFO_LEN    4096                 // stereo samples (power of 2)
#define APU_FRAME_MAX 1480                      // >= AUDIO_SAMPLES_TOTAL (2 x 738 at 44.1 kHz)
static audio_sample_t apu_frame[APU_FRAME_MAX];
static uint16_t audio_fifo[AUDIO_FIFO_LEN];    // 16-bit DAC values (mono)
static uint32_t fifo_wr, fifo_rd;
static uint32_t last_sample = (128u << 16);  // DAC mid level (0x8000)

// The card's two sound pins form ONE 16-bit DAC (as in the original
// TVC256k++ firmware): PWM channel A (GPIO46) = low byte, B (GPIO47) = high
// byte, packed as (high << 16) | low. Left + right are mixed to mono.
static inline uint16_t dac16(int32_t l, int32_t r) {
    // APU output per side: 4 channels of +-VOL_INIT_MAX (= 32767 / 8)
    int32_t v = l + r + 32768;
    if (v < 0) v = 0;
    if (v > 65535) v = 65535;
    return (uint16_t)v;
}

static inline uint32_t dac_pack(uint16_t v) {
    return ((uint32_t)(v >> 8) << 16) | (v & 0xFFu);
}

static void audio_push_gb_frame(void) {
    if (AUDIO_SAMPLES_TOTAL > APU_FRAME_MAX) return;   // (cannot happen at 44.1 kHz)
    minigb_apu_audio_callback(&apu, apu_frame);
    for (unsigned i = 0; i < AUDIO_SAMPLES; i++) {
        if (fifo_wr - fifo_rd >= AUDIO_FIFO_LEN) break;   // full: drop
        audio_fifo[fifo_wr++ & (AUDIO_FIFO_LEN - 1)] = dac16(apu_frame[2 * i], apu_frame[2 * i + 1]);
    }
}

static void audio_pop_tvc_frame(uint32_t *out) {
    for (int i = 0; i < TVC_AUDIO_SAMPLES; i++) {
        if (fifo_rd != fifo_wr) last_sample = dac_pack(audio_fifo[fifo_rd++ & (AUDIO_FIFO_LEN - 1)]);
        if (out) out[i] = last_sample;                    // underrun: hold the level
    }
    // Keep the latency low (at most ~3 TVC frames buffered)
    while (fifo_wr - fifo_rd > 3 * TVC_AUDIO_SAMPLES) fifo_rd++;
}

// PSRAM layout (emu_mem.h)
#define GB_ROM_MAX_SIZE    EMU_PSRAM_GB_ROM_MAX  // 5 MB (largest DMG carts are 4 MB)
#define GB_CART_RAM_MAX    EMU_PSRAM_GB_CART_MAX

// Screen placement in the 256x240 overlay (4 bpp, 2 pixels per byte)
#define GB_LCD_W  160
#define GB_LCD_H  144
#define FB_STRIDE 128
#define GB_X0     ((256 - GB_LCD_W) / 2) // 48 px
#define GB_Y0     ((240 - GB_LCD_H) / 2) // 48 lines

// TVC overlay colours (irgb): white, light grey, dark grey, black
static const uint8_t gb_shade_to_tvc[4] = { 15, 7, 8, 0 };
#define GB_BORDER_COLOUR 0

// The Game Boy state (~17 kB) lives in the shared machine RAM (emu_mem.h);
// if another machine ran meanwhile, the game is restarted from the ROM that
// is still in PSRAM.
static struct gb_s *gbp;
#define gb (*gbp)
_Static_assert(sizeof(struct gb_s) <= EMU_MACHINE_RAM_SIZE, "Game Boy state must fit the machine RAM");
static size_t last_rom_size = 0;
static bool psram_ok = false;
static bool rom_loaded = false;
static uint8_t *rom;       // cached XIP alias of the PSRAM
static uint8_t *cart_ram;
static size_t cart_ram_size;
static uint8_t *draw_fb;   // framebuffer of the frame being emulated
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
    if (addr < cart_ram_size) {
        cart_ram[addr] = val;
        cartsave_gb.touched = true;
    }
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
    psram_ok = emu_psram_init();
    rom = emu_psram(EMU_PSRAM_GB_ROM);
    cart_ram = emu_psram(EMU_PSRAM_GB_CART_RAM);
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
    return rom_loaded && emu_machine_ram_owner() == EMU_OWNER_GAMEBOY;
}

static const char *start_rom(size_t rom_size, bool new_cart);

const char *gameboy_resume(void) {
    if (gameboy_has_rom()) return NULL;
    if (last_rom_size == 0) return "Nincs betöltött GB ROM";
    return start_rom(last_rom_size, false);
}

const char *gameboy_start(size_t rom_size) {
    return start_rom(rom_size, true);
}

void gameboy_eject(void) {
    rom_loaded = false;
    last_rom_size = 0;
}

uint8_t *gameboy_battery_ram(size_t *size) {
    // cartridge types (header 0x147) with a battery
    static const uint8_t battery[] = { 0x03, 0x06, 0x09, 0x0D, 0x0F, 0x10, 0x13, 0x1B, 0x1E, 0x22, 0xFF };
    *size = cart_ram_size;
    if (!rom_loaded || cart_ram_size == 0) return NULL;
    for (size_t i = 0; i < sizeof(battery); i++) {
        if (rom[0x147] == battery[i]) return cart_ram;
    }
    return NULL;
}

// new_cart: false = the same cartridge again, its RAM keeps its contents
static const char *start_rom(size_t rom_size, bool new_cart) {
    gbp = (struct gb_s *)emu_machine_ram();
    emu_machine_ram_claim(EMU_OWNER_GAMEBOY);
    last_rom_size = 0;
    rom_loaded = false;
    if (!psram_ok) return "Nincs PSRAM a kártyán";
    if (rom_size < 0x150) return "Hibás GB ROM (rövid)";

    cart_ram_size = 0;
    enum gb_init_error_e err = gb_init(&gb, gb_rom_read, gb_cart_ram_read,
                                       gb_cart_ram_write, gb_error, NULL);
    switch (err) {
        case GB_INIT_NO_ERROR: break;
        case GB_INIT_CARTRIDGE_UNSUPPORTED: return "Nem támogatott cartridge";
        case GB_INIT_INVALID_CHECKSUM: return "Hibás GB ROM (checksum)";
        default: return "GB indítási hiba";
    }

    size_t save_size = 0;
    if (gb_get_save_size_s(&gb, &save_size) != 0 || save_size > GB_CART_RAM_MAX) {
        return "Túl nagy cartridge RAM";
    }
    cart_ram_size = save_size;
    if (new_cart) memset(cart_ram, 0xFF, cart_ram_size);

    gb_init_lcd(&gb, gb_lcd_draw_line);
    minigb_apu_audio_init(&apu);
    fifo_wr = fifo_rd = 0;
    last_sample = (128u << 16);
    gb.direct.joypad = 0xFF; // all released (active low)
    lock_latched = true;     // the key that started us may still be held
    rom_loaded = true;
    last_rom_size = rom_size;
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

void gameboy_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *tvc_matrix) {
    // LOCK (row 6, bit 5): ROM selector
    if (tvc_matrix[6] & 0x20) {
        if (!lock_latched) {
            lock_latched = true;
            commander_open_mode(COMMANDER_MODE_GAMEBOY);
            if (audio_buf) for (int i = 0; i < TVC_AUDIO_SAMPLES; i++) audio_buf[i] = (128u << 16);
            return;
        }
    } else {
        lock_latched = false;
    }

    if (!rom_loaded) {
        commander_open_mode(COMMANDER_MODE_GAMEBOY);
        audio_pop_tvc_frame(NULL);
        if (audio_buf) for (int i = 0; i < TVC_AUDIO_SAMPLES; i++) audio_buf[i] = (128u << 16);
        return;
    }

    update_joypad(tvc_matrix);

    // The Game Boy runs at 59.73 Hz, the TVC at 50 Hz. The sound sets the
    // pace: run Game Boy frames (1 or 2) until this TVC frame's 882 samples
    // plus one Game Boy frame of reserve are buffered, so the audio never runs
    // dry and the game runs at its real speed. Every GB frame is drawn; the
    // last one is shown.
    draw_fb = fb;
    int frames = 0;
    while (fifo_wr - fifo_rd < (uint32_t)(TVC_AUDIO_SAMPLES + AUDIO_SAMPLES) && frames < 3 && rom_loaded) {
        gb_run_frame(&gb);
        audio_push_gb_frame();
        frames++;
    }
    audio_pop_tvc_frame(audio_buf);
}
