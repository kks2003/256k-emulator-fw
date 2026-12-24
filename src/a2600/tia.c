// TIA: the five moving objects are position counters that run only while pixels
// are drawn, plus the extra clocks of HMOVE during the horizontal blank - as in
// the chip, so the tricks with them come out by themselves. The pixels are drawn
// in parts, up to each write that changes something.

#include "a2600_int.h"
#include "a2600_palette.h"
#include <string.h>

#define T (*a26)
#define FB_STRIDE 128

static inline uint32_t clock_now(void) { return T.cyc * 3u; }

// --- colours of the object combinations -------------------------------------------
static void build_mux(void) {
    for (int half = 0; half < 2; half++) {
        for (int v = 0; v < 64; v++) {
            bool p0 = v & (1 << OBJ_P0 | 1 << OBJ_M0), p1 = v & (1 << OBJ_P1 | 1 << OBJ_M1);
            bool pf = v & PF_BIT, bl = v & (1 << OBJ_BL);
            uint8_t c = 3;
            if ((T.ctrlpf & 4) && (pf || bl)) c = 2;
            else if (p0) c = 0;
            else if (p1) c = 1;
            else if (bl) c = 2;
            else if (pf) c = (T.ctrlpf & 6) == 2 ? (uint8_t)half : 2;
            T.mux[half][v] = c;
        }
    }
}

// Pairs of objects seen together -> bit. The order is that of the registers:
// CXM0P: M0P1 M0P0, CXM1P: M1P0 M1P1, CXP0FB: P0PF P0BL, CXP1FB, CXM0FB, CXM1FB,
// CXBLPF: BLPF -, CXPPMM: P0P1 M0M1
static uint16_t hits_of(uint8_t v) {
    static const uint8_t pairs[16] = {
        0x04 | 0x02, 0x04 | 0x01, 0x08 | 0x01, 0x08 | 0x02, 0x01 | 0x20, 0x01 | 0x10, 0x02 | 0x20, 0x02 | 0x10,
        0x04 | 0x20, 0x04 | 0x10, 0x08 | 0x20, 0x08 | 0x10, 0x10 | 0x20, 0xFF, 0x01 | 0x02, 0x04 | 0x08
    };
    uint16_t r = 0;
    for (int i = 0; i < 16; i++) if ((v & pairs[i]) == pairs[i]) r |= (uint16_t)(1u << i);
    return r;
}

// --- objects ------------------------------------------------------------------------
// A counter starts the scan of the image a few clocks ahead of the place of each
// copy; the reset strobes move the counter, but not a scan that is already going.
#define NO_SCAN 100

// Where the copies begin (after the main one), by NUSIZ
static const uint8_t copy_at[8][2] = { {0, 0}, {16, 0}, {32, 0}, {16, 32}, {64, 0}, {0, 0}, {32, 64}, {0, 0} };

static uint8_t reversed(uint8_t b) {
    b = (uint8_t)(b >> 4 | b << 4);
    b = (uint8_t)((b & 0xCC) >> 2 | (b & 0x33) << 2);
    return (uint8_t)((b & 0xAA) >> 1 | (b & 0x55) << 1);
}

static int player_shift(int i) { int n = T.nusiz[i] & 7; return n == 5 ? 1 : n == 7 ? 2 : 0; }

typedef struct {
    uint8_t bits;                       // the image, 0: nothing to draw
    uint8_t shift, len;                 // pixels of a bit: 1 << shift; clocks of a scan
    int8_t start;                       // the scan begins this much before the first pixel
    int16_t lead;                       // counter value at that moment
    const uint8_t *copies;
} image_t;

static image_t image_of(int i) {
    static const uint8_t none[2] = {0, 0};
    image_t m = { 0, 0, 8, -4, 156, none };
    if (i <= OBJ_P1) {
        uint8_t g = T.vdelp[i] ? T.grp_old[i] : T.grp[i];
        m.bits = T.refp[i] ? reversed(g) : g;
        m.shift = (uint8_t)player_shift(i);
        m.len = (uint8_t)(8 << m.shift);
        m.start = m.shift ? -6 : -5;
        m.lead = 155;
        m.copies = copy_at[T.nusiz[i] & 7];
    } else if (i == OBJ_BL) {
        m.len = (uint8_t)(1 << ((T.ctrlpf >> 4) & 3));
        if (T.vdelbl ? T.enabl_old : T.enabl) m.bits = 0xFF;
    } else {
        int p = i - OBJ_M0;
        m.len = (uint8_t)(1 << ((T.nusiz[p] >> 4) & 3));
        if (T.enam[p] && !T.resmp[p]) m.bits = 0xFF;
        m.copies = copy_at[T.nusiz[p] & 7];
    }
    return m;
}

// n clocks for an object; x: the pixel of the first one, below 0: in the blank
static void clock_obj(int i, int n, int x) {
    tia_obj_t *o = &T.obj[i];
    const image_t m = image_of(i);
    const uint8_t mark = (uint8_t)(1 << i);
    while (n > 0) {
        int d = o->wait;
        if (!d) {
            d = m.lead - o->count;
            if (d <= 0) d += 160;
            for (int k = 0; k < 2 && m.copies[k]; k++) {
                int e = m.lead - 160 + m.copies[k] - o->count;
                if (e <= 0) e += 160;
                if (e < d) d = e;
            }
            o->wait = (int16_t)d;
        }
        bool start = d <= n;
        if (!start) d = n;
        if (o->scan < NO_SCAN) {
            int s = o->scan, end = s + d;
            if (m.bits && x >= 0) {
                int from = s < 0 ? 0 : s, to = end > m.len ? m.len : end;
                uint8_t *q = T.over + x - s;
                if (o->moving && T.in_motion && i >= OBJ_M0 && s < 0 && end > 0) {
                    // the HMOVE clocks fall together with the ordinary ones
                    int col = (x - s) & 3;
                    if (col == 3) { from = -1; if (m.len >= 4) end++; }
                    else if (col == 2 && m.len == 1) to = 0;
                    else if (col == 1 && m.len == 2 && i == OBJ_BL && to == 2) to = 1;
                }
                if (m.shift == 0 && m.bits == 0xFF) for (int k = from; k < to; k++) q[k] |= mark;
                else for (int k = from; k < to; k++) if (m.bits & (0x80 >> (k >> m.shift))) q[k] |= mark;
            }
            o->scan = (int8_t)(end >= m.len ? NO_SCAN : end);
        }
        if (start) o->scan = m.start;
        o->wait = (int16_t)(o->wait - d);
        o->count = (int16_t)(o->count + d);
        if (o->count >= 160) o->count -= 160;
        n -= d;
        if (x >= 0) x += d;
    }
}

static bool lit_now(int i) {
    const image_t m = image_of(i);
    int s = T.obj[i].scan;
    return s >= 0 && s < m.len && (m.bits & (0x80 >> ((s >> m.shift) & 7)));
}

static void draw_to(int end) {
    if (end > 160) end = 160;
    if (T.comb && T.px < 8 && end > T.px) {     // blanked, and the counters stand
        int e = end < 8 ? end : 8;
        memset(T.out + T.px, 0, (size_t)(e - T.px));
        T.px = e;
    }
    if (end <= T.px) return;
    const int first = T.px;

    // playfield: 4 pixels a bit, the right half repeated or mirrored; a cell is
    // decided when it begins
    if (!T.pf && !T.pf_lit) {
        memset(T.over + first, 0, (size_t)(end - first));
    } else {
        for (int x = first; x < end; ) {
            int b = x >> 2, e = (b + 1) << 2;
            if (e > end) e = end;
            if (b >= 20) b = (T.ctrlpf & 1) ? 39 - b : b - 20;
            if (!(x & 3)) T.pf_lit = T.pf >> b & 1;
            for (uint8_t v = T.pf_lit ? PF_BIT : 0; x < e; x++) T.over[x] = v;
        }
    }
    const int n = end - first;
    for (int i = 0; i < OBJ_COUNT; i++) {
        tia_obj_t *o = &T.obj[i];
        if (o->scan == NO_SCAN && n < o->wait) {    // nothing happens to it
            o->wait = (int16_t)(o->wait - n);
            o->count = (int16_t)(o->count + n);
            if (o->count >= 160) o->count -= 160;
        } else {
            clock_obj(i, n, first);
        }
    }

    T.px = end;
    const uint8_t *q = T.over + first;
    if (T.vblank & 2) {
        memset(T.out + first, 0, (size_t)n);
        return;
    }
    if (!T.shown) {                             // only the collisions matter
        uint8_t seen = 0;
        for (int k = 0; k < n; k++) {
            uint8_t v = q[k];
            if (v != seen && (v & (v - 1))) T.collisions |= hits_of(seen = v);
        }
        return;
    }
    uint8_t v = 0xFF, c = 0;
    const uint8_t *mux = T.mux[first >= 80];
    uint8_t *d = T.out + first;
    for (int k = 0; k < n; k++) {
        if (first + k == 80) { mux = T.mux[1]; v = 0xFF; }
        if (q[k] != v) {
            v = q[k];
            c = T.col[mux[v]];
            if (v & (v - 1)) T.collisions |= hits_of(v);    // two or more objects
        }
        d[k] = c;
    }
}

// --- sound: two steps a line, after the schematics of the chip -------------------------
static void voice_step(int i) {
    typeof(T.voice[0]) *v = &T.voice[i];
    uint8_t c = T.audc[i];
    v->on = v->div == T.audf[i];
    v->div = (v->on || v->div == 0x1F) ? 0 : (uint8_t)(v->div + 1);
    if (!v->on) return;

    bool bit = v->noise & 1, noise_fb, pulse_fb = false;
    if ((c & 3) == 0) noise_fb = ((v->pulse ^ v->noise) & 1) || !(v->noise || v->pulse != 0x0A) || !(c & 0x0C);
    else noise_fb = ((v->noise >> 2 ^ v->noise) & 1) || v->noise == 0;
    v->hold = (c & 3) == 2 ? (v->noise & 0x1E) != 0x02 : (c & 3) == 3 ? !bit : false;
    switch (c >> 2) {
        case 0: pulse_fb = ((v->pulse >> 1 ^ v->pulse) & 1) && v->pulse != 0x0A && (c & 3); break;
        case 1: pulse_fb = !(v->pulse & 8); break;
        case 2: pulse_fb = !bit; break;
        case 3: pulse_fb = !((v->pulse & 2) || !(v->pulse & 0x0E)); break;
    }
    v->noise = (uint8_t)(v->noise >> 1 | (noise_fb ? 0x10 : 0));
    if (!v->hold) v->pulse = (uint8_t)((~(v->pulse >> 1) & 7) | (pulse_fb ? 8 : 0));
}

static void sound_step(void) {
    voice_step(0);
    voice_step(1);
    int32_t v = ((T.voice[0].pulse & 1) * T.audv[0] + (T.voice[1].pulse & 1) * T.audv[1]) * 900;
    T.dc += ((v << 8) - T.dc) >> 9;
    v -= T.dc >> 8;
    uint32_t rate = T.pal ? 31113 : 31400;
    T.sample_frac += 44100;
    while (T.sample_frac >= rate) {             // between the last two values
        T.sample_frac -= rate;
        int32_t w = (int32_t)(T.sample_frac * 256u / 44100u);
        int32_t s = v + (((T.sample_old - v) * w) >> 8) + 32768;
        if (s < 0) s = 0;
        if (s > 65535) s = 65535;
        if (T.fifo_wr - T.fifo_rd < A26_FIFO_LEN) T.fifo[T.fifo_wr++ & (A26_FIFO_LEN - 1)] = (uint16_t)s;
    }
    T.sample_old = v;
}

// --- time ---------------------------------------------------------------------------
#ifdef A26_TEST
void a26_test_line(void);
bool a26_test_hide;
#endif

static void line_shown(void) {
    T.shown = T.fb && T.lines >= T.first_line && T.lines < T.first_line + 240;
#ifdef A26_TEST
    T.shown = !a26_test_hide;
#endif
}

static void line_to_framebuffer(void) {
#ifdef A26_TEST
    a26_test_line();
#endif
    int y = T.lines - T.first_line;
    if (!T.fb || !T.shown || y < 0 || y >= 240) return;
    uint8_t *d = T.fb + y * FB_STRIDE;
    const uint8_t *p = T.pal ? pal_to_tvc : ntsc_to_tvc;
    for (const uint8_t *s = T.out; s < T.out + 160; s += 5, d += 4) {   // 5 pixels -> 8
        uint8_t a = p[s[0] >> 1], b = p[s[1] >> 1], c = p[s[2] >> 1], e = p[s[3] >> 1], f = p[s[4] >> 1];
        d[0] = (uint8_t)(a << 4 | a);
        d[1] = (uint8_t)(b << 4 | c);
        d[2] = (uint8_t)(c << 4 | e);
        d[3] = (uint8_t)(f << 4 | f);
    }
}

static void new_frame(void) {
    T.frame_lines = T.lines;
    if (T.lines > 100) {
        // NTSC: 262 lines, PAL: 312; a few pictures have to agree
        int vote = T.lines > 285 ? 1 : -1;
        T.pal_votes += vote;
        if (T.pal_votes > 5) { T.pal_votes = 5; T.pal = true; }
        if (T.pal_votes < -5) { T.pal_votes = -5; T.pal = false; }
    }
    T.first_line = T.pal ? 39 : 13;
    T.lines = 0;
    T.frame_done = true;
}

// The HMOVE clocks before this moment
static void motion_to(uint32_t until) {
    while (T.in_motion && (int32_t)(until - T.motion_next) > 0) {
        int h = (int)(T.motion_next - T.line_start);
        bool blank = h < A26_HBLANK + (T.comb ? 8 : 0);
        if (!blank) draw_to(h - A26_HBLANK);
        bool more = false;
        for (int i = 0; i < OBJ_COUNT; i++) {
            if (!T.obj[i].moving) continue;
            if (T.hm[i] == T.motion_count) { T.obj[i].moving = false; continue; }
            if (blank) clock_obj(i, 1, -1);
            more = true;
        }
        if (blank && more && !(T.vblank & 2)) {     // they can meet here as well
            uint8_t v = 0;
            for (int i = 0; i < OBJ_COUNT; i++) if (lit_now(i)) v |= (uint8_t)(1 << i);
            if (v & (v - 1)) T.collisions |= hits_of(v);
        }
        T.in_motion = more;
        if (!T.motion_rest) {
            T.motion_count = (T.motion_count + 1) & 15;
            T.motion_rest = T.motion_count == 0;
        }
        T.motion_next += 4;
    }
}

static void line_done(void) {
    sound_step();
    sound_step();
    line_to_framebuffer();
    T.lines++;
    if (T.lines >= 400) new_frame();
    line_shown();
    T.px = 0;
    T.comb = T.comb_next;
    T.comb_next = false;
    T.wsync = false;
}

// Draws everything before the given colour clock
static void run_to(uint32_t until) {
    while ((int32_t)(until - T.line_start) >= A26_LINE) {
        motion_to(T.line_start + A26_LINE);
        draw_to(160);
        line_done();
        T.line_start += A26_LINE;
    }
    motion_to(until);
    draw_to((int)(until - T.line_start) - A26_HBLANK);
}

void tia_run(void) { run_to(clock_now()); }

void tia_reset(void) {
    T.line_start = clock_now();
    T.px = 0;
    for (int i = 0; i < OBJ_COUNT; i++) T.obj[i].scan = NO_SCAN;
    T.lines = 0;
    T.first_line = 13;
    build_mux();
}

// --- registers -------------------------------------------------------------------------
static void reset_position(int i) {
    int h = (int)(clock_now() - T.line_start), edge = A26_HBLANK + (T.comb ? 8 : 0);
    tia_obj_t *o = &T.obj[i];
    int full = i < OBJ_M0 ? 5 : 4, delay = full;
    if (h < edge) {                             // the counters stand until the blank ends
        delay = full - (edge - h);
        if (delay < full - 2) delay = full - 2;
    }
    o->count = (int16_t)(160 - delay);
    o->wait = 0;
    // the ball is drawn at once, the others only if they were about to be
    if (i == OBJ_BL || o->scan < 0) {
        o->scan = (int8_t)-delay;
        if (i < OBJ_M0 && player_shift(i)) o->scan--;
    }
}

uint8_t tia_read(uint16_t addr) {
    run_to(clock_now());
    uint8_t low = T.bus & 0x3F;
    addr &= 0x0F;
    if (addr < 8) return (uint8_t)(low | ((T.collisions >> (addr * 2)) & 1) << 7 | ((T.collisions >> (addr * 2 + 1)) & 1) << 6);
    if (addr < 0x0C) {                          // paddles: charged after a while
        bool high = false;
        int p = addr - 8;
        if (!(T.vblank & 0x80) && p < 2) high = (int32_t)(clock_now() - T.dump_end) > T.paddle[p] * A26_LINE;
        return (uint8_t)(low | (high ? 0x80 : 0));
    }
    if (addr < 0x0E) {
        int p = addr - 0x0C;
        uint8_t v = T.trigger[p];
        if (T.vblank & 0x40) v = T.latch[p] &= v;
        return (uint8_t)(low | v);
    }
    return T.bus;
}

void tia_write(uint16_t addr, uint8_t val) {
    uint32_t now = clock_now();
    addr &= 0x3F;
    // the clocks a change needs to reach the picture
    static const uint8_t delay[0x2D] = {
        [0x01] = 1, [0x04] = 1, [0x05] = 1, [0x0A] = 1, [0x0B] = 1, [0x0C] = 1, [0x0D] = 2, [0x0E] = 2, [0x0F] = 2,
        [0x1B] = 1, [0x1C] = 1, [0x1D] = 1, [0x1E] = 1, [0x1F] = 1, [0x20] = 2, [0x21] = 2, [0x22] = 2, [0x23] = 2, [0x24] = 2, [0x2B] = 2
    };
    if (addr >= 0x2D) return;
    // without a change, or if it does not concern the picture, there is no need to draw
    bool draw = true;
    switch (addr) {
        case 0x02: draw = false; break;
        case 0x04: case 0x05: draw = T.nusiz[addr - 4] != val; break;
        case 0x06: case 0x07: case 0x08: case 0x09: draw = T.col[addr - 6] != (val & 0xFE); break;
        case 0x0A: draw = T.ctrlpf != val; break;
        case 0x0D: draw = (T.pf & 15) != (uint32_t)(val >> 4); break;
        case 0x0F: draw = (T.pf >> 12) != val; break;
        case 0x15: case 0x16: case 0x17: case 0x18: case 0x19: case 0x1A: draw = now - T.line_start >= A26_LINE; break;
        case 0x1D: case 0x1E: draw = T.enam[addr - 0x1D] != (val & 2); break;
        case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x2B: draw = T.in_motion; break;
        case 0x25: case 0x26: draw = T.vdelp[addr - 0x25] != (val & 1); break;
        case 0x28: case 0x29: draw = T.resmp[addr - 0x28] != (val & 2); break;
    }
    if (draw) run_to(now + delay[addr]);
    switch (addr) {
        case 0x00:
            if (!(T.vsync & 2) && (val & 2)) new_frame();
            if ((T.vsync & 2) && !(val & 2)) T.lines = 0;
            T.vsync = val;
            break;
        case 0x01:
            if (!(val & 0x40)) T.latch[0] = T.latch[1] = 0x80;
            if ((T.vblank & 0x80) && !(val & 0x80)) T.dump_end = now;
            T.vblank = val;
            break;
        case 0x02:
            if (now - T.line_start >= A26_LINE) run_to(now);    // the lines behind us do not end the wait
            T.wsync = now != T.line_start;      // at the very end of a line there is nothing to wait for
            break;
        case 0x03:                              // RSYNC: the line begins again, the objects do not notice
            line_done();
            T.line_start = now;
            break;
        case 0x04: case 0x05: {
            int i = addr - 4, wide = player_shift(i) != 0;
            T.nusiz[i] = val;
            T.obj[OBJ_P0 + i].wait = T.obj[OBJ_M0 + i].wait = 0;
            if (T.obj[i].scan < 0) T.obj[i].scan = (int8_t)(T.obj[i].scan + wide - (player_shift(i) != 0));
            break;
        }
        case 0x06: case 0x07: case 0x08: case 0x09:
            T.col[addr - 6] = val & 0xFE;
            break;
        case 0x0A:
            if ((T.ctrlpf ^ val) & 6) { T.ctrlpf = val; build_mux(); }
            T.ctrlpf = val;
            break;
        case 0x0B: case 0x0C: T.refp[addr - 0x0B] = val & 8; break;
        case 0x0D: T.pf = (T.pf & ~0x0000Fu) | (uint32_t)(val >> 4); break;
        case 0x0E: T.pf = (T.pf & ~0x00FF0u) | (uint32_t)reversed(val) << 4; break;
        case 0x0F: T.pf = (T.pf & ~0xFF000u) | (uint32_t)val << 12; break;
        case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: reset_position(addr - 0x10); break;
        case 0x15: case 0x16: T.audc[addr - 0x15] = val & 15; break;
        case 0x17: case 0x18: T.audf[addr - 0x17] = val & 31; break;
        case 0x19: case 0x1A: T.audv[addr - 0x19] = val & 15; break;
        case 0x1B: T.grp[0] = val; T.grp_old[1] = T.grp[1]; break;
        case 0x1C: T.grp[1] = val; T.grp_old[0] = T.grp[0]; T.enabl_old = T.enabl; break;
        case 0x1D: case 0x1E: T.enam[addr - 0x1D] = val & 2; break;
        case 0x1F: T.enabl = val & 2; break;
        case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: T.hm[addr - 0x20] = (uint8_t)(val >> 4 ^ 8); break;
        case 0x25: case 0x26: T.vdelp[addr - 0x25] = val & 1; break;
        case 0x27: T.vdelbl = val & 1; break;
        case 0x28: case 0x29: {
            int i = addr - 0x28;
            if (T.resmp[i] && !(val & 2)) {     // released: in the middle of the player
                int middle = (T.nusiz[i] & 7) == 5 ? 7 : (T.nusiz[i] & 7) == 7 ? 11 : 4;
                T.obj[OBJ_M0 + i].count = (int16_t)((T.obj[OBJ_P0 + i].count + 160 - middle) % 160);
                T.obj[OBJ_M0 + i].wait = 0;
            }
            T.resmp[i] = val & 2;
            break;
        }
        case 0x2A:                              // HMOVE
            run_to(now);
            motion_to(now + 6);
            if (now + 6 - T.line_start > A26_LINE) T.comb_next = true;
            else if ((int)(now + 6 - T.line_start) < A26_HBLANK && T.px == 0) T.comb = true;
            T.in_motion = true;
            T.motion_count = 0;
            T.motion_rest = false;
            T.motion_next = T.line_start + (now + 6 - T.line_start + 3) / 4 * 4;
            for (int i = 0; i < OBJ_COUNT; i++) T.obj[i].moving = true;
            break;
        case 0x2B: for (int i = 0; i < OBJ_COUNT; i++) T.hm[i] = 8; break;
        case 0x2C: T.collisions = 0; break;
    }
}
