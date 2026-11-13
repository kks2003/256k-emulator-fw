// ZX Spectrum .TAP / .TZX player (see spectrum_tape.h). Block layout after
// the TZX format specification (World of Spectrum, revision 1.20).

#include "spectrum_tape.h"
#include <string.h>

enum { P_NONE, P_PILOT, P_SYNC1, P_SYNC2, P_DATA, P_PAUSE, P_TONE, P_SEQ, P_END };

static struct {
    const uint8_t *d;
    size_t size, pos;           // next block
    bool tzx, loaded, done;

    // current block
    int phase;
    uint16_t pilot, sync1, sync2, zero, one;
    int pilot_count;
    const uint8_t *data;
    size_t data_len, data_pos;
    int bit, last_bits;         // bit index in the current byte, used bits of the last byte
    uint32_t pause_ms;
    const uint8_t *seq;         // pulse sequence (block 0x13)
    int seq_n, seq_i;
    bool second_half;           // data bits are two pulses
    size_t loop_start;
    int loop_count;

    uint32_t edge;              // tape time of the next edge
    uint8_t level;
} tp;

static inline uint16_t w16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static inline uint32_t w24(const uint8_t *p) { return (uint32_t)(p[0] | p[1] << 8 | p[2] << 16); }

const char *zxtape_insert(const uint8_t *data, size_t size, bool tzx) {
    memset(&tp, 0, sizeof(tp));
    if (tzx) {
        if (size < 10 || memcmp(data, "ZXTape!\x1A", 8) != 0) return "Nem .TZX fájl";
        tp.pos = 10;
    } else if (size < 3) {
        return "Hibás .TAP fájl";
    }
    tp.d = data;
    tp.size = size;
    tp.tzx = tzx;
    tp.loaded = true;
    tp.phase = P_NONE;
    return NULL;
}

void zxtape_eject(void) { tp.loaded = false; }
bool zxtape_loaded(void) { return tp.loaded; }
bool zxtape_finished(void) { return tp.loaded && tp.done; }

static void start_data(const uint8_t *data, size_t len, uint16_t zero, uint16_t one, int last_bits, uint32_t pause) {
    tp.data = data;
    tp.data_len = len;
    tp.data_pos = 0;
    tp.bit = 0;
    tp.zero = zero;
    tp.one = one;
    tp.last_bits = last_bits ? last_bits : 8;
    tp.pause_ms = pause;
    tp.second_half = false;
}

// Set up the next block; false at the end of the tape
static bool next_block(void) {
    for (;;) {
        if (tp.pos >= tp.size) return false;
        const uint8_t *b = tp.d + tp.pos;
        size_t left = tp.size - tp.pos;
        if (!tp.tzx) {                                  // .TAP: standard block, 1 s pause
            size_t len = w16(b);
            if (len + 2 > left) len = left - 2;
            tp.pos += 2 + len;
            if (!len) continue;
            tp.pilot = 2168; tp.sync1 = 667; tp.sync2 = 735;
            tp.pilot_count = (b[2] & 0x80) ? 3223 : 8063;
            start_data(b + 2, len, 855, 1710, 8, 1000);
            tp.phase = P_PILOT;
            return true;
        }
        uint8_t id = b[0];
        const uint8_t *p = b + 1;
        size_t blen;
        switch (id) {
            case 0x10:
                blen = 5 + w16(p + 2);
                tp.pilot = 2168; tp.sync1 = 667; tp.sync2 = 735;
                tp.pilot_count = (w16(p + 2) && (p[4] & 0x80)) ? 3223 : 8063;
                start_data(p + 4, w16(p + 2), 855, 1710, 8, w16(p));
                tp.phase = P_PILOT;
                break;
            case 0x11:
                blen = 1 + 0x12 + w24(p + 0x0F);
                tp.pilot = w16(p); tp.sync1 = w16(p + 2); tp.sync2 = w16(p + 4);
                tp.pilot_count = w16(p + 10);
                start_data(p + 0x12, w24(p + 0x0F), w16(p + 6), w16(p + 8), p[12], w16(p + 13));
                tp.phase = P_PILOT;
                break;
            case 0x12:
                blen = 5;
                tp.pilot = w16(p);
                tp.pilot_count = w16(p + 2);
                tp.phase = P_TONE;
                break;
            case 0x13:
                blen = 2 + p[0] * 2;
                tp.seq = p + 1;
                tp.seq_n = p[0];
                tp.seq_i = 0;
                tp.phase = P_SEQ;
                break;
            case 0x14:
                blen = 1 + 0x0A + w24(p + 7);
                start_data(p + 0x0A, w24(p + 7), w16(p), w16(p + 2), p[4], w16(p + 5));
                tp.phase = P_DATA;
                break;
            case 0x20:
                blen = 3;
                tp.pause_ms = w16(p) ? w16(p) : 2000;           // 0: stop the tape (we pause 2 s)
                tp.phase = P_PAUSE;
                break;
            case 0x24: blen = 3; tp.loop_count = w16(p); tp.loop_start = tp.pos + blen; tp.pos += blen; continue;
            case 0x25:
                if (tp.loop_count > 1) { tp.loop_count--; tp.pos = tp.loop_start; }
                else tp.pos += 1;
                continue;
            case 0x15: blen = 1 + 8 + w24(p + 5); tp.pos += blen; continue;
            case 0x18: case 0x19: blen = 1 + 4 + (p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24); tp.pos += blen; continue;
            case 0x21: blen = 2 + p[0]; tp.pos += blen; continue;
            case 0x22: blen = 1; tp.pos += blen; continue;
            case 0x23: blen = 3; tp.pos += blen; continue;
            case 0x26: blen = 3 + w16(p) * 2; tp.pos += blen; continue;
            case 0x27: blen = 1; tp.pos += blen; continue;
            case 0x28: blen = 3 + w16(p); tp.pos += blen; continue;
            case 0x2A: blen = 5; tp.pos += blen; continue;
            case 0x2B: blen = 6; tp.level = p[4] ? 1 : 0; tp.pos += blen; continue;
            case 0x30: blen = 2 + p[0]; tp.pos += blen; continue;
            case 0x31: blen = 3 + p[1]; tp.pos += blen; continue;
            case 0x32: blen = 3 + w16(p); tp.pos += blen; continue;
            case 0x33: blen = 2 + p[0] * 3; tp.pos += blen; continue;
            case 0x35: blen = 1 + 0x14 + (p[0x10] | p[0x11] << 8 | p[0x12] << 16 | (uint32_t)p[0x13] << 24); tp.pos += blen; continue;
            case 0x5A: blen = 10; tp.pos += blen; continue;
            default: return false;                      // unknown block: stop
        }
        if (blen > left) blen = left;
        tp.pos += blen;
        return true;
    }
}

// Length of the next pulse (T-states); toggles the level. 0: tape end.
static uint32_t next_pulse(void) {
    for (;;) {
        switch (tp.phase) {
            case P_NONE:
                if (!next_block()) { tp.phase = P_END; continue; }
                continue;
            case P_PILOT:
                if (tp.pilot_count-- > 0) { tp.level ^= 1; return tp.pilot; }
                tp.phase = P_SYNC1;
                continue;
            case P_SYNC1: tp.phase = P_SYNC2; tp.level ^= 1; return tp.sync1;
            case P_SYNC2: tp.phase = P_DATA; tp.level ^= 1; return tp.sync2;
            case P_TONE:
                if (tp.pilot_count-- > 0) { tp.level ^= 1; return tp.pilot; }
                tp.phase = P_NONE;
                continue;
            case P_SEQ:
                if (tp.seq_i < tp.seq_n) { tp.level ^= 1; return w16(tp.seq + 2 * tp.seq_i++); }
                tp.phase = P_NONE;
                continue;
            case P_DATA: {
                if (tp.data_pos >= tp.data_len) {
                    tp.phase = tp.pause_ms ? P_PAUSE : P_NONE;
                    continue;
                }
                bool last = tp.data_pos == tp.data_len - 1;
                uint8_t v = tp.data[tp.data_pos];
                uint16_t len = (v & (0x80 >> tp.bit)) ? tp.one : tp.zero;
                if (tp.second_half) {
                    tp.second_half = false;
                    if (++tp.bit >= (last ? tp.last_bits : 8)) { tp.bit = 0; tp.data_pos++; }
                } else {
                    tp.second_half = true;
                }
                tp.level ^= 1;
                return len;
            }
            case P_PAUSE: {
                // one edge 1 ms in, then low for the rest of the pause
                uint32_t t = tp.pause_ms * 3500u;
                tp.phase = P_NONE;
                tp.level = 0;
                return t;
            }
            default:
                tp.done = true;
                return 0;
        }
    }
}

uint8_t zxtape_level_at(uint32_t t) {
    if (!tp.loaded) return 0;
    while (!tp.done && t >= tp.edge) {
        uint32_t p = next_pulse();
        if (!p) break;
        tp.edge += p;
    }
    return tp.level;
}
