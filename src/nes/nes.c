// NES: cartridge files, start, the frame loop (see nes.h)

#include "nes.h"
#include "nes_int.h"
#include "gameboy.h"
#include "cartsave.h"
#include "commander.h"
#include "emu_mem.h"
#include <string.h>

_Static_assert(sizeof(nes_t) <= EMU_MACHINE_RAM_SIZE, "NES state must fit the machine RAM");

#define TVC_SAMPLES     882
#define NES_SAMPLES     735             // of one NES picture
#define SILENCE         (128u << 16)

static bool cart_loaded = false, ready = false, lock_latched = true;
static uint32_t last_sample = SILENCE;

// The ROM shares the Game Boy's 5 MB in PSRAM
uint8_t *nes_rom_buffer(size_t *max_size) {
    cartsave_detach(&cartsave_gb);
    gameboy_eject();
    *max_size = emu_psram_ok() ? EMU_PSRAM_GB_ROM_MAX : 0;
    return emu_psram(EMU_PSRAM_GB_ROM);
}

void nes_eject(void) {
    cart_loaded = ready = false;
}

const char *nes_load_cart(size_t size) {
    nes_eject();
    const uint8_t *f = emu_psram(EMU_PSRAM_GB_ROM);
    if (!f || size < 16 + 0x4000 || memcmp(f, "NES\x1A", 4) != 0) return "Hibás .NES fájl";

    bool nes20 = (f[7] & 0x0C) == 0x08;
    uint16_t mapper = (uint16_t)(f[6] >> 4 | (f[7] & 0xF0));
    if (!nes20 && (f[12] | f[13] | f[14] | f[15])) mapper &= 0x0F;      // text in an old header
    if (nes20) mapper |= (uint16_t)((f[8] & 0x0F) << 8);
    uint32_t prg = f[4] * 0x4000u, chr = f[5] * 0x2000u;
    if (nes20 && f[9]) return "Túl nagy cartridge";
    uint32_t start = 16 + ((f[6] & 4) ? 512 : 0);
    if (prg == 0 || start + prg > size) return "Hibás .NES fájl (rövid)";
    if (start + prg + chr > size) chr = (uint32_t)(size - start - prg) & ~0x1FFFu;
    if (!nes_mapper_supported(mapper)) {
        static char err[32] = "Nem támogatott mapper: ";
        char *d = err + strlen("Nem támogatott mapper: ");
        if (mapper >= 1000) return "Nem támogatott mapper";
        if (mapper >= 100) *d++ = (char)('0' + mapper / 100);
        if (mapper >= 10) *d++ = (char)('0' + mapper / 10 % 10);
        *d++ = (char)('0' + mapper % 10);
        *d = '\0';
        return err;
    }

    emu_machine_ram_claim(EMU_OWNER_NES);
    memset(nes, 0, sizeof(*nes));
    nes->mapper = mapper;
    nes->battery = (f[6] & 2) != 0;
    nes->vertical = f[6] & 1;
    nes->four_screen = (f[6] & 8) != 0;
    nes->prg_rom = f + start;
    nes->prg_size = prg;
    if (prg <= NES_PRG_SIZE) {
        memcpy(nes->prg_mem, nes->prg_rom, prg);
        nes->prg_rom = nes->prg_mem;
    }
    if (chr) {
        nes->chr_rom = f + start + prg;
        nes->chr_size = chr;
        if (chr <= NES_CHR_SIZE) {
            memcpy(nes->chr_mem, nes->chr_rom, chr);
            nes->chr_rom = nes->chr_mem;
        }
    } else {
        nes->chr_rom = nes->chr_mem;
        nes->chr_size = (mapper == 13) ? 0x4000 : 0x2000;
        nes->chr_writable = true;
    }
    cart_loaded = true;
    return nes_start(NULL, NULL);
}

const char *nes_start(uint8_t *fb0, uint8_t *fb1) {
    ready = false;
    if (!cart_loaded || emu_machine_ram_owner() != EMU_OWNER_NES) {
        cart_loaded = false;
        return "Válassz cartridge-et (.NES)";
    }
    // the battery RAM and the cartridge keep their contents
    memset(nes->ram, 0, sizeof(nes->ram));
    memset(nes->oam, 0xFF, sizeof(nes->oam));
    memset(nes->vram, 0, sizeof(nes->vram));
    if (nes->chr_writable) memset(nes->chr_mem, 0, sizeof(nes->chr_mem));
    if (!nes->battery) memset(nes->wram_mem, 0, sizeof(nes->wram_mem));
    nes->a = nes->x = nes->y = nes->s = nes->c = nes->v = nes->d = 0;
    nes->vaddr = nes->taddr = 0;
    nes->fine_x = nes->read_buf = nes->oam_addr = 0;
    nes->odd_frame = false;
    nes->strobe = false;
    nes->mmc1_last = nes->cyc - 10;
    nes->fifo_wr = nes->fifo_rd = 0;
    nes->dc = 0;
    nes_mapper_reset();
    nes_ppu_init();
    nes_ppu_reset();
    nes_apu_reset();
    nes_cpu_reset();
    nes_schedule();
    if (fb0) memset(fb0, 0, 240 * 128);
    if (fb1) memset(fb1, 0, 240 * 128);
    last_sample = SILENCE;
    lock_latched = true;
    ready = true;
    return NULL;
}

uint8_t *nes_battery_ram(size_t *size) {
    *size = NES_WRAM_SIZE;
    return (ready && nes->battery) ? nes->wram_mem : NULL;
}

static uint8_t read_pad(uint8_t j) {
    uint8_t p = 0;
    if (j & 0x08) p |= 0x01;            // A
    if (j & 0x10) p |= 0x02;            // B
    if (j & 0x02) p |= 0x10;            // up
    if (j & 0x04) p |= 0x20;            // down
    if (j & 0x40) p |= 0x40;            // left
    if (j & 0x20) p |= 0x80;            // right
    return p;
}

void nes_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *m) {
    if (m[6] & 0x20) {                  // LOCK: cartridge selector
        if (!lock_latched) {
            lock_latched = true;
            commander_open_mode(COMMANDER_MODE_NES);
            if (audio_buf) for (int i = 0; i < TVC_SAMPLES; i++) audio_buf[i] = SILENCE;
            return;
        }
    } else {
        lock_latched = false;
    }
    if (!ready) {
        if (audio_buf) for (int i = 0; i < TVC_SAMPLES; i++) audio_buf[i] = SILENCE;
        return;
    }

    uint8_t p1 = read_pad(m[8]);
    if ((m[5] & 0x40) || (m[6] & 0x04)) p1 |= 0x01;         // É, X
    if ((m[5] & 0x08) || (m[6] & 0x40)) p1 |= 0x02;         // Á, Y
    if ((m[7] & 0x20) || (m[5] & 0x20)) p1 |= 0x04;         // SPACE, Ű: SELECT
    if (m[5] & 0x10) p1 |= 0x08;                            // RETURN: START
    nes->pad[0] = p1;
    nes->pad[1] = read_pad(m[9]);

    // One or two pictures of the 60 Hz console, as many as the sound needs
    // (the first one of two is not shown, so it need not be drawn)
    int todo = 0;
    for (int have = (int)(nes->fifo_wr - nes->fifo_rd); todo < 3 && have < TVC_SAMPLES + NES_SAMPLES; have += NES_SAMPLES) todo++;
    for (; todo > 0; todo--) {
        nes->fb = (todo == 1) ? fb : NULL;
        nes_cpu_run_frame();
    }
    nes_events();
    nes_apu_run();

    for (int i = 0; i < TVC_SAMPLES; i++) {
        if (nes->fifo_rd != nes->fifo_wr) {
            uint16_t v = nes->fifo[nes->fifo_rd++ & (NES_FIFO_LEN - 1)];
            last_sample = (uint32_t)(v >> 8) << 16 | (v & 0xFF);
        }
        if (audio_buf) audio_buf[i] = last_sample;
    }
}
