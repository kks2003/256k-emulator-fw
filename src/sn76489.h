#ifndef SN76489_H
#define SN76489_H

#include <stdint.h>

// -----------------------------------------------------------------------------
// Texas Instruments SN76489A sound chip (SG-1000, ColecoVision): 3 square
// tone channels + 1 noise channel, 16 attenuation steps of 2 dB.
// Rendered at 44.1 kHz, 882 samples per 50 Hz frame; writes are applied at
// their CPU cycle within the frame. Output: signed mono sample per entry.
// -----------------------------------------------------------------------------
#define SN_SAMPLES_PER_FRAME 882

typedef struct {
    uint16_t period[3];
    uint8_t noise_ctrl;
    uint8_t atten[4];       // 0 = loudest, 15 = off
    uint8_t latch;          // latched register (0..7)

    uint32_t step;          // chip ticks (clock / 16) per sample, x256
    int cycles_per_frame;
    int pos;
    uint32_t cnt[4];
    int8_t out[3];          // +1 / -1
    uint16_t lfsr;
    uint8_t noise_out;
    uint8_t sega;           // Sega (SMS / Game Gear) noise: 16-bit register, taps 0 and 3
} sn76489_t;

void sn76489_init(sn76489_t *sn, uint32_t clock, int cpu_cycles_per_frame);
void sn76489_write(sn76489_t *sn, uint8_t val, int cycle, int16_t *buf);
// Sega Master System / Game Gear variant (call after sn76489_init)
void sn76489_set_sega(sn76489_t *sn);
void sn76489_end_frame(sn76489_t *sn, int16_t *buf);

#endif // SN76489_H
