#include "ay8912.h"
#include <string.h>

// Logarithmic DAC levels of the AY-3-8910 (normalized measured values as
// commonly used by emulators), scaled so 3 channels at full volume give
// AY_MAX_LEVEL.
static const uint16_t vol_tab[16] = {
    0, 75, 112, 159, 231, 337, 463, 748, 923, 1445, 1926, 2457, 3115, 3753, 4631, 5461,
};

static const uint8_t reg_mask[16] = {
    0xFF, 0x0F, 0xFF, 0x0F, 0xFF, 0x0F, 0x1F, 0xFF,
    0x1F, 0x1F, 0x1F, 0xFF, 0xFF, 0x0F, 0xFF, 0xFF,
};

void ay_init(ay_t *ay, uint32_t clock, int cpu_cycles_per_frame) {
    memset(ay, 0, sizeof(*ay));
    // one tick = 8 AY clocks; step = ticks per 44.1 kHz sample, x256
    ay->step = (uint32_t)(((uint64_t)clock * 256u) / (8u * 44100u));
    ay->cycles_per_frame = cpu_cycles_per_frame;
    ay_reset(ay);
}

void ay_reset(ay_t *ay) {
    memset(ay->reg, 0, sizeof(ay->reg));
    ay->reg[7] = 0xFF;          // everything off
    ay->sel = 0;
    ay->lfsr = 1;
    ay->env_hold = true;
    ay->env_vol = 0;
    ay->pos = 0;
    for (int c = 0; c < 3; c++) { ay->tone_cnt[c] = 0; ay->tone_out[c] = 0; }
}

uint8_t ay_read(const ay_t *ay) {
    return ay->reg[ay->sel];
}

static void env_restart(ay_t *ay) {
    uint8_t s = ay->reg[13];
    ay->env_attack0 = ay->env_attack = (s & 0x04) != 0;
    ay->env_k = 0;
    ay->env_hold = false;
    ay->env_cnt = 0;
    ay->env_vol = ay->env_attack ? 0 : 15;
}

static inline void env_tick(ay_t *ay) {
    if (ay->env_hold) return;
    if (++ay->env_k == 16) {
        uint8_t s = ay->reg[13];
        ay->env_k = 0;
        if (!(s & 0x08)) {                      // CONTINUE = 0: drop to 0, hold
            ay->env_hold = true;
            ay->env_vol = 0;
            return;
        }
        if (s & 0x01) {                         // HOLD
            ay->env_hold = true;
            ay->env_vol = (ay->env_attack0 ^ ((s & 0x02) != 0)) ? 15 : 0;
            return;
        }
        if (s & 0x02) ay->env_attack = !ay->env_attack;  // ALTERNATE
    }
    ay->env_vol = (uint8_t)(ay->env_attack ? ay->env_k : 15 - ay->env_k);
}

static void render(ay_t *ay, uint16_t *buf, int upto) {
    if (upto > AY_SAMPLES_PER_FRAME) upto = AY_SAMPLES_PER_FRAME;
    const uint32_t step = ay->step;
    const uint8_t mix = ay->reg[7];
    uint32_t tp[3];
    for (int c = 0; c < 3; c++) {
        uint32_t p = ay->reg[2 * c] | ((uint32_t)ay->reg[2 * c + 1] << 8);
        tp[c] = (p ? p : 1) << 8;
    }
    uint32_t np = ((ay->reg[6] ? ay->reg[6] : 1) * 2u) << 8;
    uint32_t ep_raw = ay->reg[11] | ((uint32_t)ay->reg[12] << 8);
    uint32_t ep = ((ep_raw ? ep_raw : 1) * 2u) << 8;

    for (int i = ay->pos; i < upto; i++) {
        for (int c = 0; c < 3; c++) {
            ay->tone_cnt[c] += step;
            while (ay->tone_cnt[c] >= tp[c]) {
                ay->tone_cnt[c] -= tp[c];
                ay->tone_out[c] ^= 1;
            }
        }
        ay->noise_cnt += step;
        while (ay->noise_cnt >= np) {
            ay->noise_cnt -= np;
            uint32_t bit = (ay->lfsr ^ (ay->lfsr >> 3)) & 1;
            ay->lfsr = (ay->lfsr >> 1) | (bit << 16);
            ay->noise_out = ay->lfsr & 1;
        }
        ay->env_cnt += step;
        while (ay->env_cnt >= ep) {
            ay->env_cnt -= ep;
            env_tick(ay);
        }

        uint32_t out = 0;
        for (int c = 0; c < 3; c++) {
            bool tone_ok = ay->tone_out[c] || (mix & (1u << c));
            bool noise_ok = ay->noise_out || (mix & (8u << c));
            if (tone_ok && noise_ok) {
                uint8_t a = ay->reg[8 + c];
                out += vol_tab[(a & 0x10) ? ay->env_vol : (a & 0x0F)];
            }
        }
        if (buf) buf[i] = (uint16_t)out;
    }
    if (upto > ay->pos) ay->pos = upto;
}

void ay_set_reg(ay_t *ay, uint8_t r, uint8_t val) {
    r &= 0x0F;
    ay->reg[r] = val & reg_mask[r];
    if (r == 13) env_restart(ay);
}

void ay_write(ay_t *ay, uint8_t val, int cycle, uint16_t *buf) {
    int s = (int)(((int64_t)cycle * AY_SAMPLES_PER_FRAME) / ay->cycles_per_frame);
    render(ay, buf, s);
    ay_set_reg(ay, ay->sel, val);
}

void ay_end_frame(ay_t *ay, uint16_t *buf) {
    render(ay, buf, AY_SAMPLES_PER_FRAME);
    ay->pos = 0;
}
