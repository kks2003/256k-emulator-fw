// Sound of the 2A03. The channels are followed cycle by cycle and averaged over
// every output sample (44.1 kHz), so high notes do not alias much.

#include "nes_int.h"
#include <string.h>

#define N (*nes)
#define CPU_CLOCK 1789773u
#define SAMPLE_RATE 44100u
#ifndef FRA
#define FRA 4
#define FRB 3
#endif

static const uint8_t length_table[32] = {
    10, 254, 20, 2, 40, 4, 80, 6, 160, 8, 60, 10, 14, 12, 26, 14,
    12, 16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30
};
static const uint8_t duty_bits[4] = { 0x02, 0x06, 0x1E, 0xF9 };     // bit = position
static const uint16_t noise_period[16] = { 4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068 };
static const uint16_t dmc_period[16] = { 428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54 };

static int sweep_target(int i) {
    int p = N.pulse[i].period, d = p >> N.pulse[i].sweep_shift;
    return N.pulse[i].sweep_neg ? p - d - (i == 0) : p + d;
}

// --- advance by n cycles, within one output sample --------------------------------
static void run_pulse(int i, uint32_t n, int vol) {
    typeof(N.pulse[0]) *p = &N.pulse[i];
    uint32_t period = (p->period + 1u) * 2u;
    uint8_t duty = duty_bits[p->duty];
    while (n) {
        uint32_t s = p->ctr < n ? p->ctr : n;
        if (duty >> p->pos & 1) p->area += s * (uint32_t)vol;
        n -= s;
        if (!(p->ctr -= s)) { p->ctr = period; p->pos = (p->pos + 1) & 7; }
    }
}

static void run_tri(uint32_t n) {
    typeof(N.tri) *t = &N.tri;
    uint32_t period = t->period + 1u;
    bool still = !t->len || !t->linear || t->period < 2;
    while (n) {
        uint32_t s = (still || t->ctr > n) ? n : t->ctr;
        t->area += s * (uint32_t)(t->pos < 16 ? 15 - t->pos : t->pos - 16);
        n -= s;
        if (!still && !(t->ctr -= s)) { t->ctr = period; t->pos = (t->pos + 1) & 31; }
    }
}

static void run_noise(uint32_t n, int vol) {
    typeof(N.noise) *t = &N.noise;
    while (n) {
        uint32_t s = t->ctr < n ? t->ctr : n;
        if (!(t->lfsr & 1)) t->area += s * (uint32_t)vol;
        n -= s;
        if (!(t->ctr -= s)) {
            t->ctr = t->period;
            uint16_t f = (uint16_t)((t->lfsr ^ (t->lfsr >> (t->mode ? 6 : 1))) & 1);
            t->lfsr = (uint16_t)(t->lfsr >> 1 | f << 14);
        }
    }
}

static void dmc_fill(void) {
    if (N.dmc.full || !N.dmc.left) return;
    N.dmc.buf = N.prg[(N.dmc.addr >> 13) & 3][N.dmc.addr & 0x1FFF];
    N.dmc.full = true;
    N.cyc += 4;                         // the processor waits
    N.dmc.addr = (N.dmc.addr == 0xFFFF) ? 0x8000 : (uint16_t)(N.dmc.addr + 1);
    if (--N.dmc.left == 0) {
        if (N.dmc.loop) { N.dmc.addr = N.dmc.start_addr; N.dmc.left = N.dmc.length; }
        else if (N.dmc.irq_on) nes_raise_irq(nes, NES_IRQ_DMC, N.apu_cyc * 3u);
    }
}

static void run_dmc(uint32_t n) {
    typeof(N.dmc) *t = &N.dmc;
    while (n) {
        uint32_t s = t->ctr < n ? t->ctr : n;
        t->area += s * t->level;
        n -= s;
        if (t->ctr -= s) continue;
        t->ctr = t->period;
        if (!t->silent) {
            if (t->shift & 1) { if (t->level <= 125) t->level += 2; }
            else if (t->level >= 2) t->level -= 2;
        }
        t->shift >>= 1;
        if (--t->bits == 0) {
            t->bits = 8;
            t->silent = !t->full;
            if (t->full) { t->shift = t->buf; t->full = false; dmc_fill(); }
        }
    }
}

static void output_sample(void) {
    // the linear approximation of the mixer (nesdev wiki), scaled to 1.5 x 16 bits
    uint32_t len = N.sample_len;
    int32_t v = (int32_t)(((N.pulse[0].area + N.pulse[1].area) * 369u + N.tri.area * 418u +
                           N.noise.area * 243u + N.dmc.area * 165u) / len);
    N.pulse[0].area = N.pulse[1].area = N.tri.area = N.noise.area = N.dmc.area = 0;
    N.dc += ((v << 8) - N.dc) >> 9;     // remove the DC part (about 14 Hz)
    v = v - (N.dc >> 8) + 32768;
    if (v < 0) v = 0;
    if (v > 65535) v = 65535;
    if (N.fifo_wr - N.fifo_rd < NES_FIFO_LEN) N.fifo[N.fifo_wr++ & (NES_FIFO_LEN - 1)] = (uint16_t)v;

    N.sample_frac += CPU_CLOCK % SAMPLE_RATE;
    N.sample_len = CPU_CLOCK / SAMPLE_RATE;
    if (N.sample_frac >= SAMPLE_RATE) { N.sample_frac -= SAMPLE_RATE; N.sample_len++; }
    N.sample_left = N.sample_len;
}

static int pulse_volume(int i) {
    if (!N.pulse[i].len || N.pulse[i].period < 8 || sweep_target(i) > 0x7FF) return 0;
    return N.pulse[i].constant ? N.pulse[i].vol : N.pulse[i].env;
}

static void advance(uint32_t n) {
    // nothing changes during n cycles but the channels' own counters; a silent
    // channel stands still
    int v0 = pulse_volume(0), v1 = pulse_volume(1);
    int vn = N.noise.len ? (N.noise.constant ? N.noise.vol : N.noise.env) : 0;
    while (n) {
        uint32_t s = N.sample_left < n ? N.sample_left : n;
        if (v0) run_pulse(0, s, v0);
        if (v1) run_pulse(1, s, v1);
        run_tri(s);
        if (vn) run_noise(s, vn);
        run_dmc(s);
        n -= s;
        if (!(N.sample_left -= s)) output_sample();
    }
}

// --- frame counter ------------------------------------------------------------------
#define ENVELOPE(ch) do { \
        if ((ch).env_start) { (ch).env_start = false; (ch).env = 15; (ch).env_div = (ch).vol; } \
        else if ((ch).env_div) (ch).env_div--; \
        else { (ch).env_div = (ch).vol; if ((ch).env) (ch).env--; else if ((ch).halt) (ch).env = 15; } \
    } while (0)

static void quarter_frame(void) {
    ENVELOPE(N.pulse[0]);
    ENVELOPE(N.pulse[1]);
    ENVELOPE(N.noise);
    if (N.tri.reload) N.tri.linear = N.tri.linear_load;
    else if (N.tri.linear) N.tri.linear--;
    if (!N.tri.halt) N.tri.reload = false;
}

static void half_frame(void) {
    quarter_frame();
    for (int i = 0; i < 2; i++) {
        if (N.pulse[i].len && !N.pulse[i].halt) N.pulse[i].len--;
        int t = sweep_target(i);
        if (!N.pulse[i].sweep_div && N.pulse[i].sweep_on && N.pulse[i].sweep_shift &&
            N.pulse[i].period >= 8 && t <= 0x7FF) N.pulse[i].period = (uint16_t)(t < 0 ? 0 : t);
        if (!N.pulse[i].sweep_div || N.pulse[i].sweep_reload) {
            N.pulse[i].sweep_div = N.pulse[i].sweep_period;
            N.pulse[i].sweep_reload = false;
        } else {
            N.pulse[i].sweep_div--;
        }
    }
    if (N.tri.len && !N.tri.halt) N.tri.len--;
    if (N.noise.len && !N.noise.halt) N.noise.len--;
}

// cycles from the start of the sequence; the last entry starts it again
static const uint16_t steps4[] = { 7457, 14913, 22371, 29828, 29829, 29830 };
static const uint16_t steps5[] = { 7457, 14913, 22371, 37281, 37282 };

static uint32_t step_time(void) {
    return N.frame_start + (N.frame_mode5 ? steps5 : steps4)[N.frame_step];
}

static void do_step(void) {
    int s = N.frame_step++;
    if (s == 0 || s == 2) quarter_frame();
    else if (s == 1) half_frame();
    else if (N.frame_mode5) {
        if (s == 3) half_frame();
        else { N.frame_start += 37282; N.frame_step = 0; }
    } else {
        if (!N.frame_inhibit) nes_raise_irq(nes, NES_IRQ_FRAME, N.apu_cyc * 3u);
        if (s == 4) half_frame();
        if (s == 5) { N.frame_start += 29830; N.frame_step = 0; }
    }
}

static void schedule(void) {
    uint32_t t = step_time();
    if (N.dmc.left) {                   // the next byte is read when the current one is over
        uint32_t d = N.apu_cyc + N.dmc.ctr + (N.dmc.bits - 1u) * N.dmc.period;
        if ((int32_t)(d - t) < 0) t = d;
    }
    N.apu_event = t;
}

void nes_apu_run(void) {
    uint32_t now = N.cyc;
    while ((int32_t)(now - N.apu_cyc) > 0) {
        uint32_t t = step_time();
        uint32_t to = ((int32_t)(t - now) <= 0) ? t : now;
        if ((int32_t)(to - N.apu_cyc) > 0) advance(to - N.apu_cyc);
        N.apu_cyc = to;
        if (to == t) do_step();
        else break;
    }
    schedule();
}

uint8_t nes_apu_read_status(void) {
    nes_apu_run();
    uint8_t r = (uint8_t)((N.pulse[0].len != 0) | (N.pulse[1].len != 0) << 1 | (N.tri.len != 0) << 2 |
                          (N.noise.len != 0) << 3 | (N.dmc.left != 0) << 4 | (N.bus & 0x20) |
                          ((N.irq & NES_IRQ_FRAME) ? 0x40 : 0) | ((N.irq & NES_IRQ_DMC) ? 0x80 : 0));
    N.irq &= (uint8_t)~NES_IRQ_FRAME;
    return r;
}

void nes_apu_write(uint16_t addr, uint8_t val) {
    nes_apu_run();
    if (addr < 0x4008) {
        int i = (addr >> 2) & 1;
        switch (addr & 3) {
            case 0:
                N.pulse[i].duty = val >> 6;
                N.pulse[i].halt = val & 0x20;
                N.pulse[i].constant = val & 0x10;
                N.pulse[i].vol = val & 0x0F;
                break;
            case 1:
                N.pulse[i].sweep_on = val & 0x80;
                N.pulse[i].sweep_period = (val >> 4) & 7;
                N.pulse[i].sweep_neg = val & 8;
                N.pulse[i].sweep_shift = val & 7;
                N.pulse[i].sweep_reload = true;
                break;
            case 2: N.pulse[i].period = (uint16_t)((N.pulse[i].period & 0x700) | val); break;
            case 3:
                N.pulse[i].period = (uint16_t)((N.pulse[i].period & 0xFF) | (val & 7) << 8);
                if (N.pulse[i].on) N.pulse[i].len = length_table[val >> 3];
                N.pulse[i].pos = 0;
                N.pulse[i].env_start = true;
                break;
        }
    } else switch (addr) {
        case 0x4008: N.tri.halt = val & 0x80; N.tri.linear_load = val & 0x7F; break;
        case 0x400A: N.tri.period = (uint16_t)((N.tri.period & 0x700) | val); break;
        case 0x400B:
            N.tri.period = (uint16_t)((N.tri.period & 0xFF) | (val & 7) << 8);
            if (N.tri.on) N.tri.len = length_table[val >> 3];
            N.tri.reload = true;
            break;
        case 0x400C: N.noise.halt = val & 0x20; N.noise.constant = val & 0x10; N.noise.vol = val & 0x0F; break;
        case 0x400E: N.noise.mode = val & 0x80; N.noise.period = noise_period[val & 0x0F]; break;
        case 0x400F: if (N.noise.on) N.noise.len = length_table[val >> 3]; N.noise.env_start = true; break;
        case 0x4010:
            N.dmc.irq_on = val & 0x80;
            N.dmc.loop = val & 0x40;
            N.dmc.period = dmc_period[val & 0x0F];
            if (!N.dmc.irq_on) N.irq &= (uint8_t)~NES_IRQ_DMC;
            break;
        case 0x4011: N.dmc.level = val & 0x7F; break;
        case 0x4012: N.dmc.start_addr = (uint16_t)(0xC000 | val << 6); break;
        case 0x4013: N.dmc.length = (uint16_t)(val << 4 | 1); break;
        case 0x4015:
            if (!(N.pulse[0].on = val & 1)) N.pulse[0].len = 0;
            if (!(N.pulse[1].on = val & 2)) N.pulse[1].len = 0;
            if (!(N.tri.on = val & 4)) N.tri.len = 0;
            if (!(N.noise.on = val & 8)) N.noise.len = 0;
            N.irq &= (uint8_t)~NES_IRQ_DMC;
            if (!(val & 0x10)) {
                N.dmc.left = 0;
            } else if (!N.dmc.left) {
                N.dmc.addr = N.dmc.start_addr;
                N.dmc.left = N.dmc.length;
                dmc_fill();
            }
            break;
        case 0x4017:
            N.frame_mode5 = val & 0x80;
            N.frame_inhibit = val & 0x40;
            if (N.frame_inhibit) N.irq &= (uint8_t)~NES_IRQ_FRAME;
            N.frame_start = N.cyc + ((N.cyc & 1) ? FRA : FRB);
            N.frame_step = 0;
            if (N.frame_mode5) half_frame();
            break;
    }
    schedule();
}

void nes_apu_reset(void) {
    N.apu_cyc = N.cyc;
    N.frame_start = N.cyc;
    N.frame_step = 0;
    N.frame_mode5 = N.frame_inhibit = false;
    for (int i = 0; i < 2; i++) { N.pulse[i].on = false; N.pulse[i].len = 0; N.pulse[i].ctr = 2; }
    N.tri.on = false; N.tri.len = 0; N.tri.ctr = 1;
    N.noise.on = false; N.noise.len = 0; N.noise.ctr = 4; N.noise.period = 4; N.noise.lfsr = 1;
    memset(&N.dmc, 0, sizeof(N.dmc));
    N.dmc.period = N.dmc.ctr = 428; N.dmc.bits = 8; N.dmc.silent = true;
    N.dmc.start_addr = 0xC000; N.dmc.length = 1;
    N.sample_len = N.sample_left = CPU_CLOCK / SAMPLE_RATE;
    N.irq = 0;
    schedule();
}
