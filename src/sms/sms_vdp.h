#ifndef SMS_VDP_H
#define SMS_VDP_H

#include <stdbool.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Sega Master System / Game Gear VDP (315-5124 / 315-5246 / 315-5378):
// mode 4 (4 bpp tiles, 32 colours from CRAM, 64 sprites, scrolling, line
// interrupt). Behaviour after Charles MacDonald's "Sega Master System VDP
// documentation" and the SMS Power! development wiki.
// The 192-line mode only (as nearly all games); the old TMS9918 modes are
// not emulated (SG-1000 games run on the SG-1000 emulator).
// -----------------------------------------------------------------------------

typedef struct {
    uint8_t *vram;              // 16 kB
    uint8_t cram[64];           // SMS: 32 bytes (--BBGGRR), GG: 64 (----BBBB GGGGRRRR)
    uint8_t reg[16];
    uint16_t addr;
    uint8_t code;
    uint8_t latch;
    bool second;
    uint8_t read_buf;
    uint8_t gg_cram_latch;
    uint8_t status;             // bit 7 frame, 6 sprite overflow, 5 collision
    bool line_pending;
    int line_counter;
    uint8_t vscroll;            // latched at the start of the frame
    bool gg;                    // Game Gear: 12-bit CRAM, 160x144 window
    uint8_t tvc_colour[64];     // CRAM entry -> TVC overlay colour (updated on write)
} sms_vdp_t;

void sms_vdp_init(sms_vdp_t *v, uint8_t *vram16k, bool game_gear);
uint8_t sms_vdp_read_data(sms_vdp_t *v);
uint8_t sms_vdp_read_status(sms_vdp_t *v);
void sms_vdp_write_data(sms_vdp_t *v, uint8_t val);
void sms_vdp_write_ctrl(sms_vdp_t *v, uint8_t val);
uint8_t sms_vdp_vcounter(int line);   // PAL, 192 lines

// Called at the start of each of the 313 lines: renders active lines into
// the TVC overlay (fb may be NULL), runs the line counter, sets the frame flag
void sms_vdp_line(sms_vdp_t *v, int line, uint8_t *fb);
bool sms_vdp_irq(const sms_vdp_t *v);

#endif // SMS_VDP_H
