// 2C02 picture processor. A line is drawn when it is over, or in parts: any
// write that changes the picture first draws the pixels up to that moment.

#include "nes_int.h"
#include <string.h>

#define N (*nes)
#define RENDERING (N.mask & 0x18)
#define FB_STRIDE 128
// the pattern fetches that clock the MMC3 (sprites / background at 0x1000)
#ifndef A12_PRE
#define A12_PRE 3
#endif
#ifndef A12_SPR
#define A12_SPR 260
#endif
#ifndef A12_BG
#define A12_BG 324
#endif
#ifndef NMI_OFF
#define NMI_OFF 2
#endif
#ifndef NMI_ON
#define NMI_ON 0
#endif

// The 64 colours -> the TVC's 16 (b0 blue, b1 green, b2 red, b3 intensity).
// Matched by hand: hue first, so that neighbouring shades stay apart.
static const uint8_t colour_to_tvc[64] = {
     8,  1,  1,  1,  5,  4,  4,  4,  2,  2,  2,  2,  3,  0,  0,  0,
     7,  9,  9,  5,  5,  5,  4,  4,  6,  2,  2,  2,  3,  0,  0,  0,
    15, 11,  9, 13, 13, 13, 12, 14, 14, 10, 10, 10, 11,  8,  0,  0,
    15, 11, 15, 15, 13, 13, 15, 14, 14, 14, 10, 11, 11,  7,  0,  0,
};

static uint16_t spread[256];            // bits of a byte to every other bit, bit 7 -> 15..14
static uint8_t flip[256];
static bool tables_ready = false;

static void update_pal(int i) {
    uint8_t c = N.pal[i];
    if (N.mask & 1) c &= 0x30;
    N.pal_tvc[i] = colour_to_tvc[c & 0x3F];
}

void nes_ppu_init(void) {
    if (tables_ready) return;
    for (int v = 0; v < 256; v++) {
        spread[v] = 0;
        flip[v] = 0;
        for (int b = 0; b < 8; b++) {
            if (v & (1 << b)) { spread[v] |= (uint16_t)(1u << (2 * b)); flip[v] |= (uint8_t)(0x80 >> b); }
        }
    }
    tables_ready = true;
}

void nes_ppu_reset(void) {
    static const uint8_t power_on[32] = {
        0x09,0x01,0x00,0x01,0x00,0x02,0x02,0x0D,0x08,0x10,0x08,0x24,0x00,0x00,0x04,0x2C,
        0x09,0x01,0x34,0x03,0x00,0x04,0x00,0x14,0x08,0x3A,0x00,0x02,0x00,0x20,0x2C,0x08
    };
    memcpy(N.pal, power_on, 32);
    N.ctrl = N.mask = N.status = 0;
    N.w = false;
    for (int i = 0; i < 32; i++) update_pal(i);
    N.line = 0;
    N.stage = 0;
    N.line_dot = N.cyc * 3u;
    N.ppu_event_dot = N.line_dot;
}

// --- one line ----------------------------------------------------------------
static void evaluate_sprites(void) {
    N.spr0_on_line = false;
    if (N.spr_on_line) {
        memset(N.spr, 0, 256);
        memset(N.opaque, 0, sizeof(N.opaque));
        N.spr_on_line = false;
    }
    if (!RENDERING) return;
    unsigned h = (N.ctrl & 0x20) ? 16 : 8;
    int found = 0, above = N.line - 1;
    const uint8_t *o = N.oam, *oam_end = N.oam + 256;
    for (; o != oam_end; o += 4) {
        unsigned row = (unsigned)(above - o[0]);
        if (row >= h) continue;
        int i = (int)(o - N.oam) >> 2;
        if (++found > 8) { N.status |= 0x20; break; }
        uint8_t attr = o[2];
        if (attr & 0x80) row = h - 1 - row;
        uint16_t a;
        if (h == 16) a = (uint16_t)((o[1] & 1) << 12 | (o[1] & 0xFE) << 4 | (row & 8) << 1 | (row & 7));
        else a = (uint16_t)((N.ctrl & 0x08) << 9 | o[1] << 4 | row);
        const uint8_t *p = &N.chr[a >> 10][a & 0x3FF];
        uint8_t lo = p[0], hi = p[8];
        if (!(lo | hi)) continue;
        if (!(attr & 0x40)) { lo = flip[lo]; hi = flip[hi]; }       // now bit 0 is the left pixel
        N.spr_on_line = true;
        uint32_t bits = spread[lo] | (uint32_t)spread[hi] << 1;
        uint8_t extra = (uint8_t)((attr & 3) << 2 | (attr & 0x20) | (i == 0 ? 0x40 : 0) | 0x80);
        if (i == 0) N.spr0_on_line = true;
        uint8_t *d = &N.spr[o[3]];
        for (; bits; bits >>= 2, d++) {
            if ((bits & 3) && !*d) *d = (uint8_t)(extra | (bits & 3));
        }
    }
    memset(N.spr + 256, 0, 8);
}

// The background from tile_base on; also notes which pixels are opaque
static void draw_background(int first, int end) {
    uint16_t v = N.vaddr;
    int pos = first - N.tile_base + N.fine_x;
    int coarse = (v & 0x1F) + (pos >> 3);
    int nt = ((v >> 10) & 3) ^ ((coarse >> 5) & 1);
    coarse &= 0x1F;
    int cy = (v >> 5) & 0x1F;
    uint32_t table = (uint32_t)((N.ctrl & 0x10) << 8 | ((v >> 12) & 7));
    const uint8_t *const *chr = &N.chr[table >> 10];
    uint32_t row = table & 0x3FF;
    const uint8_t *name = N.nt[nt] + (cy << 5);
    const uint8_t *attr = N.nt[nt] + (0x3C0 | (cy >> 2) << 3);
    int at_shift = (cy & 2) << 1;
    // the pixels go tile by tile into a line with room at both ends
    uint8_t *out = N.out + 8;
    uint8_t keep[8];
    int x = first - (pos & 7);
    memcpy(keep, out + x, 8);
    uint8_t *opaque = N.opaque + 1;
    int sh = x & 7;
    uint32_t backdrop = N.pal_tvc[0];
    for (; x < end; x += 8) {
        uint32_t t = (uint32_t)name[coarse] << 4 | row;
        const uint8_t *p = &chr[t >> 10][t & 0x3FF];
        uint32_t lo = p[0], hi = p[8];
        uint8_t *d = out + x;
        if (lo | hi) {
            const uint8_t *pal = &N.pal_tvc[((attr[coarse >> 2] >> (at_shift | (coarse & 2))) & 3) << 2];
            uint8_t c[4] = { (uint8_t)backdrop, pal[1], pal[2], pal[3] };
            uint32_t w = spread[lo] | (uint32_t)spread[hi] << 1;
            d[0] = c[w >> 14];
            d[1] = c[(w >> 12) & 3];
            d[2] = c[(w >> 10) & 3];
            d[3] = c[(w >> 8) & 3];
            d[4] = c[(w >> 6) & 3];
            d[5] = c[(w >> 4) & 3];
            d[6] = c[(w >> 2) & 3];
            d[7] = c[w & 3];
        } else {
            memset(d, (int)backdrop, 8);
        }
        if (N.spr_on_line) {
            uint32_t o = (lo | hi) << (8 - sh);     // x may be -7..-1: opaque[-1]
            uint8_t *q = &opaque[x >> 3];
            q[0] |= (uint8_t)(o >> 8);
            q[1] |= (uint8_t)o;
        }
        if (++coarse == 32) {
            coarse = 0;
            nt ^= 1;
            name = N.nt[nt] + (cy << 5);
            attr = N.nt[nt] + (0x3C0 | (cy >> 2) << 3);
        }
    }
    if (pos & 7) memcpy(out + first - (pos & 7), keep, (size_t)(pos & 7));
}

static void draw_sprites(int first, int end) {
    uint8_t *out = N.out + 8;
    bool look_for_hit = N.spr0_on_line && !(N.status & 0x40);
    for (int x = first; x < end; x++) {
        if (!(x & 3)) while (x < end && !*(const uint32_t *)&N.spr[x]) x += 4;
        if (x >= end) break;
        uint8_t s = N.spr[x];
        if (!s) continue;
        bool b = (N.opaque[1 + (x >> 3)] >> (7 - (x & 7))) & 1;
        if (look_for_hit && (s & 0x40) && b && x != 255) {
            N.status |= 0x40;
            look_for_hit = false;
        }
        if (!b || !(s & 0x20)) out[x] = N.pal_tvc[0x10 | (s & 0x0F)];
    }
}

static void draw_to(int end) {
    if (end > 256) end = 256;
    int first = N.px;
    if (end <= first) return;
    N.px = end;
    // a picture nobody sees: only the sprite 0 hit matters
    if (!N.fb && (!N.spr0_on_line || (N.status & 0x40))) return;

    if (!RENDERING || !(N.mask & 0x08)) {
        uint8_t c = N.pal_tvc[0];
        if (!RENDERING && (N.vaddr & 0x3F00) == 0x3F00) c = N.pal_tvc[N.vaddr & 0x1F];
        memset(N.out + 8 + first, c, (size_t)(end - first));
        if (!RENDERING) return;
    } else {
        draw_background(first, end);
        if (!(N.mask & 0x02) && first < 8) {        // the left 8 pixels are hidden
            memset(N.out + 8 + first, N.pal_tvc[0], (size_t)((end < 8 ? end : 8) - first));
            N.opaque[1] = 0;
        }
    }
    if ((N.mask & 0x10) && N.spr_on_line) {
        if (!(N.mask & 0x04) && first < 8) memset(N.spr, 0, 8);
        draw_sprites(first, end);
    }
}

static void line_to_framebuffer(void) {
    if (!N.fb) return;
    uint16_t *d = (uint16_t *)(N.fb + N.line * FB_STRIDE);
    const uint32_t *s = (const uint32_t *)(N.out + 8);
    for (int i = 0; i < 64; i++) {      // 4 pixels, high nibble = left one
        uint32_t w = s[i];
        w = (w << 4 | w >> 8) & 0x00FF00FF;
        d[i] = (uint16_t)(w | w >> 8);
    }
}

static inline int dot_now(void) { return (int)(N.cyc * 3u - N.line_dot); }

void nes_ppu_split(void) {
    if (N.line < 240 && N.stage == 1) draw_to(dot_now() - 1);
}

// --- scrolling -----------------------------------------------------------------
static void inc_y(void) {
    if ((N.vaddr & 0x7000) != 0x7000) { N.vaddr += 0x1000; return; }
    N.vaddr &= 0x0FFF;
    int cy = (N.vaddr >> 5) & 0x1F;
    if (cy == 29) { cy = 0; N.vaddr ^= 0x0800; }
    else if (cy == 31) cy = 0;
    else cy++;
    N.vaddr = (uint16_t)((N.vaddr & ~0x03E0) | cy << 5);
}
static void inc_x(void) {
    if ((N.vaddr & 0x1F) == 0x1F) N.vaddr = (uint16_t)((N.vaddr & ~0x1F) ^ 0x0400);
    else N.vaddr++;
}

// A12 changes made by the program through 0x2006 / 0x2007
static void address_changed(void) {
    bool hi = (N.vaddr & 0x1000) != 0;
    if (hi && !N.a12 && (int32_t)(N.cyc * 3u - N.a12_low) >= 9) nes_mapper_a12_rise(N.cyc * 3u);
    if (!hi && N.a12) N.a12_low = N.cyc * 3u;
    N.a12 = hi;
}

static void next_line(int dots) {
    N.line_dot += (uint32_t)dots;
    N.stage = 0;
    if (++N.line > 261) { N.line = 0; N.odd_frame = !N.odd_frame; }
}

void nes_ppu_run(void) {
    while ((int32_t)(N.cyc * 3u - N.ppu_event_dot) >= 0) {
        int next = 341;                 // dot of the next event on this line
        if (N.line < 240 || N.line == 261) {
            bool pre = N.line == 261;
            switch (N.stage++) {
                case 0:
                    if (!pre) {
                        N.px = 0;
                        N.tile_base = 0;
                        evaluate_sprites();
                        next = 257;
                        break;
                    }
                    next = 1;
                    N.stage = 10;
                    break;
                case 10:                // pre-render line: flags off
                    N.status &= 0x1F;
                    // the first background pattern after the vertical blank
                    if (RENDERING && (N.ctrl & 0x10) && !N.a12) nes_mapper_a12_rise(N.ppu_event_dot + A12_PRE);
                    N.stage = 1;
                    next = 257;
                    break;
                case 1:
                    if (!pre) { draw_to(256); line_to_framebuffer(); }
                    if (RENDERING) {
                        inc_y();
                        N.vaddr = (uint16_t)((N.vaddr & ~0x041F) | (N.taddr & 0x041F));
                    }
                    next = A12_SPR;
                    break;
                case 2: {               // the sprite patterns are read from here on
                    bool spr_high = (N.ctrl & 0x20) || (N.ctrl & 0x08);
                    if (RENDERING && spr_high && !(N.ctrl & 0x10)) nes_mapper_a12_rise(N.ppu_event_dot);
                    next = 304;
                    break;
                }
                case 3:
                    if (pre && RENDERING) N.vaddr = (uint16_t)((N.vaddr & 0x041F) | (N.taddr & 0x7BE0));
                    next = A12_BG;
                    break;
                case 4: {               // the patterns of the next line's background
                    bool spr_high = (N.ctrl & 0x20) == 0 && (N.ctrl & 0x08);
                    if (RENDERING && !spr_high && (N.ctrl & 0x10)) nes_mapper_a12_rise(N.ppu_event_dot);
                    next = 338;
                    break;
                }
                case 5:
                    next = (pre && N.odd_frame && RENDERING) ? 340 : 341;
                    break;
                default: {
                    int len = (int)(N.ppu_event_dot - N.line_dot);
                    next_line(len);
                    next = 0;
                    break;
                }
            }
        } else if (N.line == 241 && N.stage == 0) {
            N.stage = 1;
            next = 1;
        } else if (N.line == 241 && N.stage == 1) {
            N.stage = 2;
            if (!N.vbl_suppress) {
                N.status |= 0x80;
                if (N.ctrl & 0x80) { N.nmi_pending = true; N.nmi_dot = N.ppu_event_dot; }
            }
            N.vbl_suppress = false;
            N.frame_done = true;
        } else if (N.stage == 0) {
            if (N.line == 240) evaluate_sprites();      // (for the overflow flag)
            N.stage = 2;
        } else {
            next_line(341);
            next = 0;
        }
        N.ppu_event_dot = N.line_dot + (uint32_t)next;
    }
}

// --- registers -------------------------------------------------------------------
static uint8_t *vram_at(uint16_t a) { return &N.nt[(a >> 10) & 3][a & 0x3FF]; }

uint8_t nes_ppu_read(uint16_t addr) {
    switch (addr & 7) {
        case 2: {
            if (N.spr0_on_line && !(N.status & 0x40)) nes_ppu_split();
            uint8_t r = (uint8_t)((N.status & 0xE0) | (N.latch & 0x1F));
            if (N.line == 241) {        // reading at the very moment the flag is set
                int d = dot_now();
                if (d == 0) N.vbl_suppress = true;
                if (d >= 1 && d <= 2) N.nmi_pending = false;
            }
            N.status &= 0x7F;
            N.w = false;
            N.latch = r;
            break;
        }
        case 4:
            if ((N.line < 240 || N.line == 261) && RENDERING && dot_now() >= 1 && dot_now() <= 64) N.latch = 0xFF;
            else N.latch = N.oam[N.oam_addr];
            break;
        case 7: {
            uint16_t a = N.vaddr & 0x3FFF;
            if (a >= 0x3F00) {
                uint8_t c = N.pal[(a & 3) ? (a & 0x1F) : (a & 0x0F)];
                if (N.mask & 1) c &= 0x30;
                N.latch = (uint8_t)((N.latch & 0xC0) | c);
                N.read_buf = *vram_at(a);
            } else {
                N.latch = N.read_buf;
                N.read_buf = (a < 0x2000) ? N.chr[a >> 10][a & 0x3FF] : *vram_at(a);
            }
            goto step_address;
        }
        default: break;                 // write-only: the last value on the PPU's bus
    }
    return N.latch;

step_address:
    if (RENDERING && (N.line < 240 || N.line == 261)) { nes_ppu_split(); inc_x(); inc_y(); }
    else N.vaddr = (uint16_t)((N.vaddr + ((N.ctrl & 4) ? 32 : 1)) & 0x7FFF);
    address_changed();
    return N.latch;
}

void nes_ppu_write(uint16_t addr, uint8_t val) {
    N.latch = val;
    switch (addr & 7) {
        case 0:
            nes_ppu_split();
            if ((val & 0x80) && !(N.ctrl & 0x80) && (N.status & 0x80) &&
                !(N.line == 261 && N.stage == 10 && dot_now() >= NMI_ON)) N.nmi_delay = true;
            if (!(val & 0x80) && N.line == 241 && dot_now() <= NMI_OFF) N.nmi_pending = false;
            N.ctrl = val;
            N.taddr = (uint16_t)((N.taddr & ~0x0C00) | (val & 3) << 10);
            break;
        case 1:
            nes_ppu_split();
            if ((N.mask ^ val) & 1) {
                N.mask = val;
                for (int i = 0; i < 32; i++) update_pal(i);
            }
            N.mask = val;
            break;
        case 3: N.oam_addr = val; break;
        case 4:
            if (RENDERING && (N.line < 240 || N.line == 261)) { N.oam_addr += 4; break; }
            N.oam[N.oam_addr] = ((N.oam_addr & 3) == 2) ? (val & 0xE3) : val;
            N.oam_addr++;
            break;
        case 5:
            if (!N.w) {
                nes_ppu_split();
                N.fine_x = val & 7;
                N.taddr = (uint16_t)((N.taddr & ~0x1F) | val >> 3);
            } else {
                N.taddr = (uint16_t)((N.taddr & 0x0C1F) | (val & 7) << 12 | (val & 0xF8) << 2);
            }
            N.w = !N.w;
            break;
        case 6:
            if (!N.w) {
                N.taddr = (uint16_t)((N.taddr & 0xFF) | (val & 0x3F) << 8);
            } else {
                nes_ppu_split();
                N.taddr = (uint16_t)((N.taddr & 0x7F00) | val);
                N.vaddr = N.taddr;
                if (N.line < 240 && N.stage == 1) N.tile_base = N.px & ~7;
                address_changed();
            }
            N.w = !N.w;
            break;
        case 7: {
            uint16_t a = N.vaddr & 0x3FFF;
            if (a >= 0x3F00) {
                nes_ppu_split();
                a &= 0x1F;
                val &= 0x3F;
                N.pal[a] = val;
                update_pal(a);
                if (!(a & 3)) { N.pal[a ^ 0x10] = val; update_pal(a ^ 0x10); }
            } else if (a >= 0x2000) {
                *vram_at(a) = val;
            } else if (N.chr_writable) {
                ((uint8_t *)N.chr[a >> 10])[a & 0x3FF] = val;
            }
            if (RENDERING && (N.line < 240 || N.line == 261)) { nes_ppu_split(); inc_x(); inc_y(); }
            else N.vaddr = (uint16_t)((N.vaddr + ((N.ctrl & 4) ? 32 : 1)) & 0x7FFF);
            address_changed();
            break;
        }
    }
}
