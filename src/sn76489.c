// SN76489A: register writes as in the TI data sheet (latch byte 1rrr dddd,
// data byte 0-dddddd), 15-bit noise shift register with white-noise taps on
// bits 0 and 1 (as MAME's sn76489a configuration). Sega variant (SMS / Game
// Gear, as MAME's segapsg): 16-bit register, white-noise taps on bits 0 and 3.

#include "sn76489.h"
#include <string.h>
#include <stdbool.h>

// 2 dB per step, step 15 = off; 4 channels at full volume = +-16000
static const int16_t vol_tab[16] = {
    4000, 3177, 2524, 2005, 1592, 1265, 1005, 798, 634, 504, 400, 318, 252, 200, 159, 0,
};

void sn76489_init(sn76489_t *sn, uint32_t clock, int cpu_cycles_per_frame) {
    memset(sn, 0, sizeof(*sn));
    sn->step = (uint32_t)(((uint64_t)clock * 256u) / (16u * 44100u));
    sn->cycles_per_frame = cpu_cycles_per_frame;
    for (int c = 0; c < 4; c++) sn->atten[c] = 15;
    for (int c = 0; c < 3; c++) { sn->period[c] = 0x400; sn->out[c] = 1; }
    sn->lfsr = 0x4000;
}

static inline uint16_t lfsr_reset(const sn76489_t *sn) {
    return sn->sega ? 0x8000 : 0x4000;
}

void sn76489_set_sega(sn76489_t *sn) {
    sn->sega = 1;
    sn->lfsr = lfsr_reset(sn);
}

static inline void noise_shift(sn76489_t *sn) {
    if (sn->sega) {
        uint16_t fb = (sn->noise_ctrl & 4) ? ((sn->lfsr ^ (sn->lfsr >> 3)) & 1) : (sn->lfsr & 1);
        sn->lfsr = (uint16_t)((sn->lfsr >> 1) | (fb << 15));
        sn->noise_out = sn->lfsr & 1;
        return;
    }
    uint16_t fb = (sn->noise_ctrl & 4) ? ((sn->lfsr ^ (sn->lfsr >> 1)) & 1) : (sn->lfsr & 1);
    sn->lfsr = (uint16_t)((sn->lfsr >> 1) | (fb << 14));
    sn->noise_out = sn->lfsr & 1;
}

static void render(sn76489_t *sn, int16_t *buf, int upto) {
    if (upto > SN_SAMPLES_PER_FRAME) upto = SN_SAMPLES_PER_FRAME;
    bool tone2_noise = (sn->noise_ctrl & 3) == 3;
    // Noise shift rate: clock/512, /1024, /2048 (= every 32 / 64 / 128 ticks
    // of clock/16), or once per full period of tone channel 2
    uint32_t np = (0x20u << (sn->noise_ctrl & 3)) << 8;
    for (int i = sn->pos; i < upto; i++) {
        int32_t s = 0;
        for (int c = 0; c < 3; c++) {
            uint32_t p = (sn->period[c] ? sn->period[c] : 0x400) << 8;
            sn->cnt[c] += sn->step;
            while (sn->cnt[c] >= p) {
                sn->cnt[c] -= p;
                sn->out[c] = (int8_t)-sn->out[c];
                if (c == 2 && tone2_noise && sn->out[c] > 0) noise_shift(sn);
            }
            // period 1 is a DC level on the real chip (used for sample playback)
            s += (sn->period[c] <= 1 ? 1 : sn->out[c]) * vol_tab[sn->atten[c]];
        }
        if (!tone2_noise) {
            sn->cnt[3] += sn->step;
            while (sn->cnt[3] >= np) {
                sn->cnt[3] -= np;
                noise_shift(sn);
            }
        }
        s += (sn->noise_out ? 1 : -1) * vol_tab[sn->atten[3]];
        if (buf) buf[i] = (int16_t)s;
    }
    if (upto > sn->pos) sn->pos = upto;
}

void sn76489_write(sn76489_t *sn, uint8_t val, int cycle, int16_t *buf) {
    int s = (int)(((int64_t)cycle * SN_SAMPLES_PER_FRAME) / sn->cycles_per_frame);
    render(sn, buf, s);
    if (val & 0x80) {
        sn->latch = (val >> 4) & 7;
        uint8_t ch = sn->latch >> 1;
        if (sn->latch & 1) {
            sn->atten[ch] = val & 0x0F;
        } else if (ch < 3) {
            sn->period[ch] = (uint16_t)((sn->period[ch] & 0x3F0) | (val & 0x0F));
        } else {
            sn->noise_ctrl = val & 0x07;
            sn->lfsr = lfsr_reset(sn);
        }
    } else {
        uint8_t ch = sn->latch >> 1;
        if (sn->latch & 1) {
            sn->atten[ch] = val & 0x0F;
        } else if (ch < 3) {
            sn->period[ch] = (uint16_t)((sn->period[ch] & 0x00F) | ((val & 0x3F) << 4));
        } else {
            sn->noise_ctrl = val & 0x07;
            sn->lfsr = lfsr_reset(sn);
        }
    }
}

void sn76489_end_frame(sn76489_t *sn, int16_t *buf) {
    render(sn, buf, SN_SAMPLES_PER_FRAME);
    sn->pos = 0;
}
