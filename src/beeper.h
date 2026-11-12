#ifndef BEEPER_H
#define BEEPER_H

#include <stdint.h>

// 1-bit speaker -> 44.1 kHz audio frame (882 stereo samples, 8-bit PWM levels
// packed as (L << 16) | R), shared by the simple 8-bit machines.
#define BEEPER_SAMPLES_PER_FRAME 882

typedef struct {
    uint8_t level;      // current speaker level (0/1)
    int last_cycle;     // CPU cycle (in this frame) of the last change
} beeper_t;

static inline void beeper_fill(uint32_t *buf, int from_cycle, int to_cycle,
                               int cycles_per_frame, uint8_t level) {
    if (!buf) return;
    int a = (int)(((int64_t)from_cycle * BEEPER_SAMPLES_PER_FRAME) / cycles_per_frame);
    int b = (int)(((int64_t)to_cycle * BEEPER_SAMPLES_PER_FRAME) / cycles_per_frame);
    if (a < 0) a = 0;
    if (b > BEEPER_SAMPLES_PER_FRAME) b = BEEPER_SAMPLES_PER_FRAME;
    uint32_t s = level ? ((210u << 16) | 210u) : ((40u << 16) | 40u);
    for (int i = a; i < b; i++) buf[i] = s;
}

// Speaker changed at `cycle` (cycles since the start of this frame)
static inline void beeper_set(beeper_t *bp, uint32_t *buf, int cycle,
                              int cycles_per_frame, uint8_t level) {
    if (level == bp->level) return;
    beeper_fill(buf, bp->last_cycle, cycle, cycles_per_frame, bp->level);
    bp->last_cycle = cycle;
    bp->level = level;
}

// End of frame: fill the rest of the buffer, restart counting
static inline void beeper_end_frame(beeper_t *bp, uint32_t *buf, int cycles_per_frame) {
    beeper_fill(buf, bp->last_cycle, cycles_per_frame, cycles_per_frame, bp->level);
    bp->last_cycle = 0;
}

#endif // BEEPER_H
