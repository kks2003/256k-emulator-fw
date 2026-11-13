#ifndef AY8912_H
#define AY8912_H

#include <stdbool.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// General Instrument AY-3-8910 / 8912 sound chip (ZX Spectrum 128K, MSX, ...)
// Rendered at 44.1 kHz, 882 samples per 50 Hz frame. Register writes are
// applied at their CPU cycle within the frame, so music drivers that change
// registers mid-frame sound right.
//
// Output: unsigned mono level 0..AY_MAX_LEVEL per sample (3 channels summed).
// -----------------------------------------------------------------------------
#define AY_SAMPLES_PER_FRAME 882
#define AY_MAX_LEVEL         16383

typedef struct {
    uint8_t reg[16];
    uint8_t sel;            // selected register

    uint32_t step;          // clock/8 ticks per output sample (x256)
    int cycles_per_frame;   // CPU cycles per 50 Hz frame (for write timing)
    int pos;                // next sample index to render in this frame

    uint32_t tone_cnt[3];
    uint8_t tone_out[3];
    uint32_t noise_cnt;
    uint32_t lfsr;
    uint8_t noise_out;
    uint32_t env_cnt;
    int env_k;              // step within the envelope cycle (0..15)
    bool env_attack;        // current direction (1: rising)
    bool env_attack0;       // direction at the shape write
    bool env_hold;
    uint8_t env_vol;
} ay_t;

// clock: AY clock in Hz (e.g. 1773400 on the Spectrum 128K)
void ay_init(ay_t *ay, uint32_t clock, int cpu_cycles_per_frame);
void ay_reset(ay_t *ay);

static inline void ay_select(ay_t *ay, uint8_t r) { ay->sel = r & 0x0F; }
uint8_t ay_read(const ay_t *ay);
// Write the selected register at `cycle` (CPU cycles since the frame start);
// the samples up to that moment are rendered into buf first.
void ay_write(ay_t *ay, uint8_t val, int cycle, uint16_t *buf);
// Set a register directly (snapshot loading), no rendering
void ay_set_reg(ay_t *ay, uint8_t r, uint8_t val);
// Render the rest of the frame into buf (AY_SAMPLES_PER_FRAME samples)
void ay_end_frame(ay_t *ay, uint16_t *buf);

#endif // AY8912_H
