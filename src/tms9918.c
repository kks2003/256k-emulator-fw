// TMS9918A / TMS9929A VDP (register layout and modes as in the TI data
// manual "TMS9918A/TMS9928A/TMS9929A Video Display Processors").

#include "tms9918.h"
#include <string.h>

// TMS9918 colour -> TVC overlay colour (irgb: b0 blue, b1 green, b2 red,
// b3 intensity). The TVC has 16 fixed colours; closest choices:
static const uint8_t tms_to_tvc[16] = {
    0,  // 0 transparent (replaced by the backdrop)
    0,  // 1 black
    2,  // 2 medium green
    10, // 3 light green
    1,  // 4 dark blue
    9,  // 5 light blue
    4,  // 6 dark red
    11, // 7 cyan
    12, // 8 medium red
    12, // 9 light red
    6,  // 10 dark yellow
    14, // 11 light yellow
    2,  // 12 dark green
    13, // 13 magenta
    7,  // 14 grey
    15, // 15 white
};

void tms9918_init(tms9918_t *v, uint8_t *vram16k) {
    memset(v, 0, sizeof(*v));
    v->vram = vram16k;
    memset(v->vram, 0, 0x4000);
}

void tms9918_reset(tms9918_t *v) {
    memset(v->reg, 0, sizeof(v->reg));
    v->status = 0;
    v->addr = 0;
    v->second = false;
    v->read_buf = 0;
}

void tms9918_write_data(tms9918_t *v, uint8_t val) {
    v->second = false;
    v->vram[v->addr] = val;
    v->read_buf = val;
    v->addr = (v->addr + 1) & 0x3FFF;
}

uint8_t tms9918_read_data(tms9918_t *v) {
    v->second = false;
    uint8_t r = v->read_buf;
    v->read_buf = v->vram[v->addr];
    v->addr = (v->addr + 1) & 0x3FFF;
    return r;
}

void tms9918_write_ctrl(tms9918_t *v, uint8_t val) {
    if (!v->second) {
        v->latch = val;
        v->second = true;
        v->addr = (v->addr & 0x3F00) | val;
        return;
    }
    v->second = false;
    if (val & 0x80) {                       // register write
        v->reg[val & 0x07] = v->latch;
    } else {                                // VRAM address
        v->addr = (uint16_t)(((val & 0x3F) << 8) | v->latch);
        if (!(val & 0x40)) {                // read set-up: prefetch
            v->read_buf = v->vram[v->addr];
            v->addr = (v->addr + 1) & 0x3FFF;
        }
    }
}

uint8_t tms9918_read_status(tms9918_t *v) {
    uint8_t s = v->status;
    v->status &= 0x1F;                      // clear F, 5S, C
    v->second = false;
    return s;
}

// -----------------------------------------------------------------------------
// Rendering
// -----------------------------------------------------------------------------
static void draw_sprites(tms9918_t *v, int y, uint8_t *line, bool *fifth_done) {
    const uint8_t *sat = v->vram + ((v->reg[5] & 0x7F) << 7);
    const uint8_t *spg = v->vram + ((v->reg[6] & 0x07) << 11);
    int size = (v->reg[1] & 0x02) ? 16 : 8;
    int mag = v->reg[1] & 0x01;
    int dsize = size << mag;
    uint8_t occupied[256 + 64];
    memset(occupied, 0, sizeof(occupied));
    int count = 0;

    for (int i = 0; i < 32; i++, sat += 4) {
        uint8_t sy_raw = sat[0];
        if (sy_raw == 0xD0) break;
        int sy = (sy_raw >= 0xE1) ? (int)sy_raw - 255 : (int)sy_raw + 1;
        int row = y - sy;
        if (row < 0 || row >= dsize) continue;

        if (++count > 4) {
            if (!*fifth_done && !(v->status & 0x40)) {
                v->status = (uint8_t)((v->status & 0xA0) | 0x40 | i);
                *fifth_done = true;
            }
            break;
        }
        row >>= mag;
        uint8_t name = (size == 16) ? (sat[2] & 0xFC) : sat[2];
        const uint8_t *pat = spg + name * 8;
        uint16_t bits = (uint16_t)(pat[row] << 8);
        if (size == 16) bits |= pat[row + 16];
        int x = sat[1] - ((sat[3] & 0x80) ? 32 : 0);
        uint8_t col = sat[3] & 0x0F;

        for (int px = 0; px < size; px++) {
            if (!(bits & (0x8000 >> px))) continue;
            for (int d = 0; d <= mag; d++) {
                int sx = x + (px << mag) + d;
                if (sx < 0 || sx > 255) continue;
                if (occupied[sx]) {
                    v->status |= 0x20;      // collision
                } else {
                    occupied[sx] = 1;
                    if (col) line[sx] = col;
                }
            }
        }
    }
}

static void render_line(tms9918_t *v, int y, uint8_t *line, bool *fifth_done) {
    uint8_t backdrop = v->reg[7] & 0x0F;
    if (!(v->reg[1] & 0x40)) {                          // display blanked
        memset(line, backdrop, 256);
        return;
    }
    bool m1 = v->reg[1] & 0x10, m2 = v->reg[1] & 0x08, m3 = v->reg[0] & 0x02;
    const uint8_t *nt = v->vram + ((v->reg[2] & 0x0F) << 10);
    int crow = y >> 3, prow = y & 7;

    if (m1) {                                           // Text: 40 x 6 pixels
        uint8_t fg = v->reg[7] >> 4, bg = backdrop;
        const uint8_t *pg = v->vram + ((v->reg[4] & 0x07) << 11);
        memset(line, backdrop, 256);
        for (int c = 0; c < 40; c++) {
            uint8_t p = pg[nt[crow * 40 + c] * 8 + prow];
            for (int b = 0; b < 6; b++) line[8 + c * 6 + b] = (p & (0x80 >> b)) ? fg : bg;
        }
        return;                                         // no sprites in text mode
    }
    if (m2) {                                           // Multicolor: 4x4 blocks
        const uint8_t *pg = v->vram + ((v->reg[4] & 0x07) << 11);
        for (int c = 0; c < 32; c++) {
            uint8_t p = pg[nt[crow * 32 + c] * 8 + ((crow & 3) << 1) + ((y >> 2) & 1)];
            for (int b = 0; b < 4; b++) {
                line[c * 8 + b] = p >> 4;
                line[c * 8 + 4 + b] = p & 0x0F;
            }
        }
    } else if (m3) {                                    // Graphics II
        int third = crow >> 3;
        uint16_t pg_base = (v->reg[4] & 0x04) << 11, ct_base = (v->reg[3] & 0x80) << 6;
        uint16_t pg_mask = (uint16_t)(((v->reg[4] & 0x03) << 8) | 0xFF);
        // R3 bits 0-6 mask colour table address bits 6-12 (= index bits 3-9)
        uint16_t ct_mask = (uint16_t)(((v->reg[3] & 0x7F) << 3) | 0x07);
        for (int c = 0; c < 32; c++) {
            uint16_t idx = (uint16_t)((third << 8) | nt[crow * 32 + c]);
            uint8_t p = v->vram[pg_base | ((idx & pg_mask) << 3) | prow];
            uint8_t k = v->vram[ct_base | ((idx & ct_mask) << 3) | prow];
            uint8_t fg = k >> 4, bg = k & 0x0F;
            for (int b = 0; b < 8; b++) line[c * 8 + b] = (p & (0x80 >> b)) ? fg : bg;
        }
    } else {                                            // Graphics I
        const uint8_t *pg = v->vram + ((v->reg[4] & 0x07) << 11);
        const uint8_t *ct = v->vram + (v->reg[3] << 6);
        for (int c = 0; c < 32; c++) {
            uint8_t name = nt[crow * 32 + c];
            uint8_t p = pg[name * 8 + prow];
            uint8_t k = ct[name >> 3];
            uint8_t fg = k >> 4, bg = k & 0x0F;
            for (int b = 0; b < 8; b++) line[c * 8 + b] = (p & (0x80 >> b)) ? fg : bg;
        }
    }
    draw_sprites(v, y, line, fifth_done);
}

void tms9918_line(tms9918_t *v, int y, uint8_t *fb) {
    uint8_t backdrop = tms_to_tvc[v->reg[7] & 0x0F];
    uint8_t bb = (uint8_t)(backdrop << 4 | backdrop);
    if (y == 0) {
        v->fifth_done = false;
        if (fb) memset(fb, bb, 24 * 128);               // top border
    }
    uint8_t line[256];
    render_line(v, y, line, &v->fifth_done);
    if (!fb) return;
    uint8_t *dst = fb + (24 + y) * 128;
    for (int x = 0; x < 256; x += 2) {
        uint8_t a = line[x] ? tms_to_tvc[line[x]] : backdrop;
        uint8_t b = line[x + 1] ? tms_to_tvc[line[x + 1]] : backdrop;
        *dst++ = (uint8_t)(a << 4 | b);
    }
}

void tms9918_vblank(tms9918_t *v, uint8_t *fb) {
    uint8_t backdrop = tms_to_tvc[v->reg[7] & 0x0F];
    uint8_t bb = (uint8_t)(backdrop << 4 | backdrop);
    if (fb) memset(fb + 216 * 128, bb, 24 * 128);       // bottom border
    v->status |= 0x80;                                  // frame flag
}
