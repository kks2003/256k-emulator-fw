#ifndef NES_INT_H
#define NES_INT_H

// Shared by the parts of the NES emulator (see nes.h)

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "emu_mem.h"

#define NES_FIFO_LEN    4096            // samples (power of 2)
#define NES_WRAM_SIZE   0x8000
#define NES_CHR_SIZE    0x8000          // CHR RAM, or a copy of a small CHR ROM
#define NES_PRG_SIZE    0x8000          // copy of a small PRG ROM

typedef struct {
    // --- CPU ---
    uint32_t cyc;                       // bus cycles since the reset (wraps)
    uint16_t pc;
    uint8_t a, x, y, s;
    uint8_t c, v, d, i;                 // flags, 0 / 1
    uint8_t n, z;                       // N = bit 7 of n, Z = (z == 0)
    uint8_t i_poll;                     // I flag as the interrupt logic sees it
    bool nmi_pending, nmi_delay, jammed;
    uint8_t irq;                        // NES_IRQ_* lines
    uint32_t nmi_dot, irq_dot;          // when they came (dot time)
    uint8_t bus;                        // last value on the data bus
    uint32_t next_event;                // cycle at which nes_events() is due
    uint8_t ram[0x800];

    // --- memory map ---
    const uint8_t *prg[4];              // 8 kB pages at 0x8000
    const uint8_t *chr[8];              // 1 kB pages
    uint8_t *nt[4];                     // name tables
    uint8_t *wram;                      // 0x6000-0x7FFF, NULL: none
    bool chr_writable, wram_writable;

    // --- cartridge ---
    const uint8_t *prg_rom, *chr_rom;
    uint32_t prg_size, chr_size;
    uint16_t mapper;
    bool battery, four_screen, vertical;
    uint8_t reg[16];                    // mapper registers
    uint32_t mmc1_last;
    uint8_t irq_count, irq_latch;
    bool irq_reload, irq_enabled;
    uint32_t a12_low;                   // when PPU A12 went low (outside rendering)
    bool a12;

    // --- PPU ---
    uint32_t line_dot;                  // dot time (3 x cyc) at which the line began
    uint32_t ppu_event_dot;             // next PPU event
    int line;                           // 0..261 (261: pre-render)
    int stage;                          // next event of the line
    bool odd_frame, frame_done;
    uint8_t ctrl, mask, status, oam_addr, latch, read_buf, fine_x;
    bool w, vbl_suppress;
    uint16_t vaddr, taddr;
    uint8_t oam[256], pal[32], pal_tvc[32];
    int px;                             // pixels of the line drawn so far
    int tile_base;                      // where the coarse X in vaddr applies
    bool spr0_on_line;
    uint8_t spr[256 + 8] __attribute__((aligned(4)));               // sprite pixels of this line
    bool spr_on_line;
    uint8_t opaque[40];                 // background pixels (bits), from x = -8
    uint8_t out[8 + 256 + 8] __attribute__((aligned(4)));   // TVC colours of this line
    uint8_t *fb;

    // --- controllers ---
    uint8_t pad[2], shift[2];
    bool strobe;

    // --- APU ---
    uint32_t apu_cyc, apu_event;
    uint32_t frame_start;               // of the frame counter
    int frame_step;
    bool frame_mode5, frame_inhibit;
    struct {
        uint16_t period; uint32_t ctr; uint8_t pos, duty, len, env, env_div, vol;
        bool halt, constant, env_start, sweep_on, sweep_neg, sweep_reload, on;
        uint8_t sweep_div, sweep_period, sweep_shift;
        uint32_t area;
    } pulse[2];
    struct { uint16_t period; uint32_t ctr; uint8_t pos, len, linear, linear_load; bool halt, reload, on; uint32_t area; } tri;
    struct { uint16_t period; uint32_t ctr; uint16_t lfsr; uint8_t len, env, env_div, vol; bool halt, constant, env_start, mode, on; uint32_t area; } noise;
    struct { uint16_t period, addr, start_addr, left, length; uint32_t ctr; uint8_t level, shift, bits, buf; bool full, silent, loop, irq_on; uint32_t area; } dmc;
    uint32_t sample_frac, sample_len, sample_left;
    int32_t dc;
    uint32_t fifo_wr, fifo_rd;

    // --- memories ---
    uint8_t vram[0x1000];
    uint8_t wram_mem[NES_WRAM_SIZE] __attribute__((aligned(4)));
    uint8_t chr_mem[NES_CHR_SIZE];
    uint8_t prg_mem[NES_PRG_SIZE];
    uint16_t fifo[NES_FIFO_LEN];
} nes_t;

#define NES_IRQ_FRAME  0x01
#define NES_IRQ_DMC    0x02
#define NES_IRQ_MAPPER 0x04

static inline void nes_raise_irq(nes_t *n, uint8_t line, uint32_t dot) {
    if (!n->irq) n->irq_dot = dot;
    n->irq |= line;
}

#define nes ((nes_t *)(void *)emu_machine_ram_mem)      // a constant address: no pointer to reload

// nes_cpu.c
void nes_cpu_reset(void);
void nes_cpu_run_frame(void);           // until the PPU has finished a picture
void nes_events(void);                  // PPU / APU events up to nes->cyc
void nes_schedule(void);

// nes_ppu.c
void nes_ppu_init(void);
void nes_ppu_reset(void);
void nes_ppu_run(void);
void nes_ppu_split(void);               // draw the line so far: something changes now
uint8_t nes_ppu_read(uint16_t addr);
void nes_ppu_write(uint16_t addr, uint8_t val);

// nes_apu.c
void nes_apu_reset(void);
void nes_apu_run(void);                 // catch up with nes->cyc
uint8_t nes_apu_read_status(void);
void nes_apu_write(uint16_t addr, uint8_t val);

// nes_mapper.c
bool nes_mapper_supported(uint16_t mapper);
void nes_mapper_reset(void);
void nes_mapper_write(uint16_t addr, uint8_t val);   // 0x8000-0xFFFF
void nes_mapper_write_low(uint16_t addr, uint8_t val); // 0x4020-0x7FFF without RAM
void nes_mapper_a12_rise(uint32_t dot); // MMC3 line counter

#endif // NES_INT_H
