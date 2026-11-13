#ifndef TMS9918_H
#define TMS9918_H

#include <stdbool.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Texas Instruments TMS9918A / TMS9929A video display processor
// (SG-1000, ColecoVision, MSX1). 256x192, 16 colours, 32 sprites, drawn
// line by line.
// Modes: Graphics I, Graphics II, Text (40x24, 6-pixel characters) and
// Multicolor; sprites 8x8 / 16x16, magnified, max. 4 per line (5th sprite
// flag), collision flag. The picture is drawn into the TVC overlay
// (256x240, 4 bpp) with 24 lines of backdrop colour above and below.
// -----------------------------------------------------------------------------

typedef struct {
    uint8_t *vram;          // 16 kB
    uint8_t reg[8];
    uint8_t status;
    uint16_t addr;
    uint8_t latch;          // first byte of a control port pair
    bool second;            // waiting for the second control byte
    uint8_t read_buf;
    bool fifth_done;        // 5th sprite flag already set in this frame
} tms9918_t;

void tms9918_init(tms9918_t *v, uint8_t *vram16k);
void tms9918_reset(tms9918_t *v);

void tms9918_write_data(tms9918_t *v, uint8_t val);
void tms9918_write_ctrl(tms9918_t *v, uint8_t val);
uint8_t tms9918_read_data(tms9918_t *v);
uint8_t tms9918_read_status(tms9918_t *v);   // clears the frame / sprite flags

// Interrupt request: frame flag set and interrupts enabled (R1 bit 5)
static inline bool tms9918_irq(const tms9918_t *v) {
    return (v->status & 0x80) && (v->reg[1] & 0x20);
}

// Draw active line y (0..191) into fb (may be NULL: sprite flags only).
// Called line by line while the CPU runs, so register and VRAM changes in
// the middle of the picture (split screens) show as on the real chip.
void tms9918_line(tms9918_t *v, int y, uint8_t *fb);

// Start of the vertical blank: borders into fb, set the frame flag
void tms9918_vblank(tms9918_t *v, uint8_t *fb);

#endif // TMS9918_H
