#ifndef A2600_INT_H
#define A2600_INT_H

// Shared by the parts of the Atari 2600 emulator (see a2600.h)

#include "m6502.h"
#include <stddef.h>

#define A26_FIFO_LEN 4096               // samples (power of 2)
#define A26_ROM_MAX  0x10000
#define A26_LINE     228                // colour clocks of a line, 3 per CPU cycle
#define A26_HBLANK   68

enum { OBJ_P0, OBJ_P1, OBJ_M0, OBJ_M1, OBJ_BL, OBJ_COUNT };
#define PF_BIT 0x20                     // (1 << OBJ_x are the others)

typedef struct {
    int16_t count;                      // position counter, 0..159: 0 = first pixel of the main copy
    int16_t wait;                       // clocks to the next start of a scan, 0: not known
    int8_t scan;                        // pixel of the image that is being drawn, below 0: about to begin
    bool moving;                        // gets HMOVE clocks
} tia_obj_t;

typedef struct {
    M6502_STATE

    // --- TIA picture ---
    uint32_t line_start;                // colour clock (3 x cyc) of the current line
    int px;                             // pixels of the line drawn so far
    int lines;                          // since the end of the vertical sync
    int frame_lines;                    // of the last picture
    bool frame_done, wsync;
    bool comb, comb_next;               // HMOVE: the first 8 pixels are blanked
    bool pf_lit;                        // the playfield cell being drawn
    bool in_motion;                     // HMOVE clocks are running
    uint32_t motion_next;               // colour clock of the next one
    uint8_t motion_count;               // 0..15, then it rests at 0
    bool motion_rest;
    tia_obj_t obj[OBJ_COUNT];
    uint8_t hm[OBJ_COUNT];              // number of clocks: HMxx high nibble ^ 8
    uint8_t vsync, vblank, nusiz[2], refp[2], ctrlpf;
    uint8_t col[4];                     // COLUP0, COLUP1, COLUPF, COLUBK
    uint8_t grp[2], grp_old[2], vdelp[2];
    uint8_t enam[2], enabl, enabl_old, vdelbl, resmp[2];
    uint32_t pf;                        // 20 bits, bit 0 = leftmost
    uint8_t mux[2][64];                 // objects of a pixel -> index in col[], left / right half
    uint16_t collisions;                // CXxx bits, see tia.c
    uint8_t over[160 + 4];              // objects of the pixels being drawn
    uint8_t out[160 + 4];               // colours of the line
    uint8_t *fb;
    int first_line;                     // of the picture shown at the top
    bool shown;                         // the current line goes to the framebuffer
    bool pal;
    int pal_votes;

    // --- TIA sound ---
    uint8_t audc[2], audf[2], audv[2];
    struct { uint8_t div, noise, pulse; bool on, noise_bit, hold, feedback; } voice[2];
    uint32_t sample_frac;
    int32_t sample_old, dc;
    uint32_t fifo_wr, fifo_rd;

    // --- RIOT ---
    uint8_t riot_ram[128];
    uint8_t porta, ddra, portb, ddrb;
    uint8_t swcha, swchb;               // what the sticks and switches give
    uint32_t timer_start;               // cycle of the write
    uint16_t timer_value;
    uint8_t timer_shift, timer_flag, pa7_flag, pa7_old;
    bool pa7_rising, timer_fast;

    // --- controls ---
    uint8_t trigger[2], latch[2];
    uint32_t dump_end;                  // paddles: colour clock when the charging began
    int paddle[2];                      // 0..

    // --- cartridge ---
    uint8_t cart_type;
    uint32_t rom_size;
    const uint8_t *slice[4];            // 1 kB each
    uint8_t *cart_ram_wr;               // boards with RAM
    uint8_t bank, bank2;
    bool plain_middle;                  // nothing but ROM at 0x200-0xFDF
    bool fe_armed;
    struct {
        uint8_t top[8], bottom[8], flag[8], rng;
        uint16_t counter[8];
        bool music[8];
        uint32_t cyc, frac;
    } dpc;
    uint8_t cart_ram[0x8000] __attribute__((aligned(4)));
    uint8_t rom[A26_ROM_MAX];
    uint16_t fifo[A26_FIFO_LEN];
} a2600_t;

#define a26 ((a2600_t *)(void *)emu_machine_ram_mem)

// tia.c
void tia_reset(void);
void tia_run(void);                     // catch up with the processor
uint8_t tia_read(uint16_t addr);
void tia_write(uint16_t addr, uint8_t val);

// a2600_cart.c
const char *cart_setup(void);           // rom[], rom_size are filled
void cart_reset(void);
uint8_t cart_read(uint16_t addr);
void cart_fe(uint16_t addr);             // every access, for the FE board
void cart_write(uint16_t addr, uint8_t val);
void cart_bus(uint16_t addr);           // accesses outside the cartridge (FE, 3F boards)

#endif // A2600_INT_H
