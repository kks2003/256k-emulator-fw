// Sega Master System / Game Gear VDP, mode 4 (see sms_vdp.h).

#include "sms_vdp.h"
#include <string.h>

// SMS / GG colour (2 bits per channel after reduction) -> nearest of the 16
// fixed TVC colours (IGRB: b0 blue, b1 green, b2 red, b3 intensity; channel
// level: off 0 / 85 bright, on 170 / 255 bright)
static uint8_t rgb222_to_tvc[64];
static bool lut_ready = false;

static void build_lut(void) {
    static const int lv[4] = { 0, 85, 170, 255 };
    for (int c = 0; c < 64; c++) {
        int r = lv[c & 3], g = lv[(c >> 2) & 3], b = lv[(c >> 4) & 3];
        int best = 0, best_d = 1 << 30;
        for (int t = 0; t < 16; t++) {
            int i = (t >> 3) & 1;
            int tr = (t & 4) ? (i ? 255 : 170) : (i ? 85 : 0);
            int tg = (t & 2) ? (i ? 255 : 170) : (i ? 85 : 0);
            int tb = (t & 1) ? (i ? 255 : 170) : (i ? 85 : 0);
            int d = 3 * (r - tr) * (r - tr) + 4 * (g - tg) * (g - tg) + 2 * (b - tb) * (b - tb);
            if (d < best_d) { best_d = d; best = t; }
        }
        rgb222_to_tvc[c] = (uint8_t)best;
    }
    lut_ready = true;
}

static void update_colour(sms_vdp_t *v, int idx) {
    if (v->gg) {
        int e = idx & 0x3E;
        uint8_t lo = v->cram[e], hi = v->cram[e + 1];
        int r = (lo & 0x0F) >> 2, g = (lo >> 4) >> 2, b = (hi & 0x0F) >> 2;
        v->tvc_colour[e >> 1] = rgb222_to_tvc[r | g << 2 | b << 4];
    } else {
        v->tvc_colour[idx & 31] = rgb222_to_tvc[v->cram[idx & 31] & 0x3F];
    }
}

void sms_vdp_init(sms_vdp_t *v, uint8_t *vram16k, bool game_gear) {
    if (!lut_ready) build_lut();
    memset(v, 0, sizeof(*v));
    v->vram = vram16k;
    v->gg = game_gear;
    memset(v->vram, 0, 0x4000);
    // power-on register values (as the BIOS leaves them, games set their own)
    v->reg[0] = 0x36; v->reg[1] = 0x80; v->reg[2] = 0xFF; v->reg[3] = 0xFF;
    v->reg[4] = 0xFF; v->reg[5] = 0xFF; v->reg[6] = 0xFB; v->reg[10] = 0xFF;
    for (int i = 0; i < 32; i++) update_colour(v, i * (game_gear ? 2 : 1));
}

uint8_t sms_vdp_read_data(sms_vdp_t *v) {
    v->second = false;
    uint8_t r = v->read_buf;
    v->read_buf = v->vram[v->addr & 0x3FFF];
    v->addr = (v->addr + 1) & 0x3FFF;
    return r;
}

uint8_t sms_vdp_read_status(sms_vdp_t *v) {
    uint8_t r = (uint8_t)(v->status | 0x1F);
    v->status = 0;
    v->line_pending = false;
    v->second = false;
    return r;
}

void sms_vdp_write_data(sms_vdp_t *v, uint8_t val) {
    v->second = false;
    if (v->code == 3) {
        if (v->gg) {
            if (!(v->addr & 1)) {
                v->gg_cram_latch = val;
            } else {
                v->cram[(v->addr - 1) & 0x3E] = v->gg_cram_latch;
                v->cram[v->addr & 0x3F] = val;
                update_colour(v, v->addr & 0x3F);
            }
        } else {
            v->cram[v->addr & 31] = val;
            update_colour(v, v->addr & 31);
        }
    } else {
        v->vram[v->addr & 0x3FFF] = val;
    }
    v->read_buf = val;
    v->addr = (v->addr + 1) & 0x3FFF;
}

void sms_vdp_write_ctrl(sms_vdp_t *v, uint8_t val) {
    if (!v->second) {
        v->latch = val;
        v->addr = (uint16_t)((v->addr & 0x3F00) | val);
        v->second = true;
        return;
    }
    v->second = false;
    v->code = val >> 6;
    v->addr = (uint16_t)(v->latch | ((val & 0x3F) << 8));
    if (v->code == 0) {
        v->read_buf = v->vram[v->addr];
        v->addr = (v->addr + 1) & 0x3FFF;
    } else if (v->code == 2) {
        v->reg[val & 0x0F] = v->latch;
    }
}

uint8_t sms_vdp_vcounter(int line) {
    return (uint8_t)(line <= 0xF2 ? line : line - 57);   // PAL: 00..F2, BA..FF
}

bool sms_vdp_irq(const sms_vdp_t *v) {
    return ((v->status & 0x80) && (v->reg[1] & 0x20)) || (v->line_pending && (v->reg[0] & 0x10));
}

// One 256-pixel line of mode 4: out[] = CRAM index (0..31)
static void render_mode4(sms_vdp_t *v, int y, uint8_t *out) {
    const uint8_t *vram = v->vram;
    uint8_t backdrop = (uint8_t)(16 + (v->reg[7] & 0x0F));
    if (!(v->reg[1] & 0x40)) {                          // display off
        memset(out, backdrop, 256);
        return;
    }

    // Background
    uint8_t prio[256 + 8];
    uint16_t name_base = (uint16_t)((v->reg[2] & 0x0E) << 10);
    uint8_t hscroll = (v->reg[0] & 0x40) && y < 16 ? 0 : v->reg[8];
    int fine = hscroll & 7, coarse = hscroll >> 3;
    for (int col = 0; col < 33; col++) {
        int sx = col * 8 + fine - 8;                    // screen x of this tile's pixel 0
        int locked = (v->reg[0] & 0x80) && col - 1 >= 24;   // right 8 columns: no vertical scroll
        int row = locked ? y : (y + v->vscroll) % 224;
        int tc = (col - 1 - coarse) & 31;
        uint16_t ea = (uint16_t)(name_base + (row >> 3) * 64 + tc * 2);
        uint16_t e = (uint16_t)(vram[ea & 0x3FFF] | vram[(ea + 1) & 0x3FFF] << 8);
        int tr = row & 7;
        if (e & 0x0400) tr = 7 - tr;                    // vertical flip
        const uint8_t *t = &vram[((e & 0x1FF) * 32 + tr * 4) & 0x3FFF];
        uint8_t pal = (e & 0x0800) ? 16 : 0;
        bool pr = (e & 0x1000) != 0;
        for (int px = 0; px < 8; px++) {
            int x = sx + px;
            if (x < 0 || x > 255) continue;
            int bit = (e & 0x0200) ? px : 7 - px;       // horizontal flip
            uint8_t c = (uint8_t)(((t[0] >> bit) & 1) | (((t[1] >> bit) & 1) << 1) |
                                  (((t[2] >> bit) & 1) << 2) | (((t[3] >> bit) & 1) << 3));
            out[x] = (uint8_t)(pal + c);
            prio[x] = (uint8_t)(pr && c);
        }
    }

    // Sprites (up to 8 per line; the first in the table is in front)
    uint16_t sat = (uint16_t)((v->reg[5] & 0x7E) << 7);
    int h = (v->reg[1] & 0x02) ? 16 : 8;
    int zoom = (v->reg[1] & 0x01) ? 2 : 1;
    uint16_t tile_base = (v->reg[6] & 0x04) ? 0x100 : 0;
    int shift = (v->reg[0] & 0x08) ? 8 : 0;
    uint8_t spr[256];
    memset(spr, 0, sizeof(spr));
    int count = 0;
    for (int i = 0; i < 64; i++) {
        int sy = vram[sat + i];
        if (sy == 0xD0) break;
        sy += 1;
        if (sy > 240) sy -= 256;
        int r = y - sy;
        if (r < 0 || r >= h * zoom) continue;
        if (++count > 8) { v->status |= 0x40; break; }
        r /= zoom;
        int sx = vram[sat + 0x80 + i * 2] - shift;
        uint16_t tile = (uint16_t)(vram[sat + 0x81 + i * 2] | tile_base);
        if (h == 16) tile &= ~1;
        tile = (uint16_t)(tile + (r >> 3));
        const uint8_t *t = &vram[(tile * 32 + (r & 7) * 4) & 0x3FFF];
        for (int px = 0; px < 8 * zoom; px++) {
            int x = sx + px;
            if (x < 0 || x > 255) continue;
            int bit = 7 - px / zoom;
            uint8_t c = (uint8_t)(((t[0] >> bit) & 1) | (((t[1] >> bit) & 1) << 1) |
                                  (((t[2] >> bit) & 1) << 2) | (((t[3] >> bit) & 1) << 3));
            if (!c) continue;
            if (spr[x]) { v->status |= 0x20; continue; }  // collision, front one stays
            spr[x] = (uint8_t)(16 + c);
        }
    }
    for (int x = 0; x < 256; x++) {
        if (spr[x] && !prio[x]) out[x] = spr[x];
    }
    if (v->reg[0] & 0x20) memset(out, backdrop, 8);       // left column blanked
}

void sms_vdp_line(sms_vdp_t *v, int line, uint8_t *fb) {
    if (line == 0) v->vscroll = v->reg[9];
    if (line < 192 && fb) {
        uint8_t idx[256];
        render_mode4(v, line, idx);
        const uint8_t *tc = v->tvc_colour;
        if (v->gg) {
            // Game Gear: the 160x144 window (x 48..207, y 24..167) in the middle
            if (line >= 24 && line < 168) {
                uint8_t *dst = fb + (48 + line - 24) * 128;
                memset(dst, 0, 24);
                for (int x = 48; x < 208; x += 2) dst[x / 2] = (uint8_t)(tc[idx[x]] << 4 | tc[idx[x + 1]]);
                memset(dst + 104, 0, 24);
            }
        } else {
            uint8_t *dst = fb + (24 + line) * 128;
            for (int x = 0; x < 256; x += 2) dst[x / 2] = (uint8_t)(tc[idx[x]] << 4 | tc[idx[x + 1]]);
        }
    }
    if (line == 192 && fb) {
        uint8_t b = v->tvc_colour[16 + (v->reg[7] & 0x0F)];
        uint8_t bb = (uint8_t)(b << 4 | b);
        if (v->gg) {
            memset(fb, 0, 48 * 128);
            memset(fb + 192 * 128, 0, 48 * 128);
        } else {
            memset(fb, bb, 24 * 128);
            memset(fb + 216 * 128, bb, 24 * 128);
        }
    }

    // Line counter: runs on lines 0..192, reloaded on the others
    if (line <= 192) {
        if (v->line_counter == 0) {
            v->line_counter = v->reg[10];
            v->line_pending = true;
        } else {
            v->line_counter--;
        }
    } else {
        v->line_counter = v->reg[10];
    }
    if (line == 192) v->status |= 0x80;                  // frame interrupt (line 0xC1 on hardware)
}
