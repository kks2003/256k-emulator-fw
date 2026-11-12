#include "spectrum_ula.h"
#include <string.h>

// TVC256k++ 16-color palette codes:
// 0: Black, 1: Blue, 2: Green, 3: Cyan, 4: Red, 5: Magenta, 6: Brown/Amber, 7: Light Gray,
// 8: Transparent, 9: Light Blue, 10: Light Green, 11: Light Cyan, 12: Light Red, 13: Light Magenta, 14: Yellow, 15: White

const uint8_t spec_to_tvc_normal[8] = {
    0,   // 0: Black
    1,   // 1: Blue
    4,   // 2: Red
    5,   // 3: Magenta
    2,   // 4: Green
    3,   // 5: Cyan
    6,   // 6: Yellow (darker)
    7    // 7: White (standard gray)
};

const uint8_t spec_to_tvc_bright[8] = {
    0,   // 0: Black
    9,   // 1: Bright Blue
    12,  // 2: Bright Red
    13,  // 3: Bright Magenta
    10,  // 4: Bright Green
    11,  // 5: Bright Cyan
    14,  // 6: Bright Yellow
    15   // 7: Bright White
};

void spectrum_ula_render_frame(const uint8_t *spec_vram,
                               uint8_t border_color,
                               bool flash_state,
                               uint8_t *tvc_fb) {
    uint8_t b_col = spec_to_tvc_normal[border_color & 7];
    uint8_t b_byte = (uint8_t)((b_col << 4) | b_col);

    // 1. Top Border: 24 lines of 128 bytes
    memset(tvc_fb, b_byte, 24 * 128);

    // 2. Active Display: 192 lines (lines 24 to 215)
    uint8_t *dst = tvc_fb + (24 * 128);
    const uint8_t *attr_base = spec_vram + 6144;

    for (int y = 0; y < 192; y++) {
        // Spectrum non-linear address calculation:
        // y = (third * 64) + (char_row * 8) + line_in_char
        int third = y >> 6;
        int line_in_char = y & 7;
        int char_row = (y >> 3) & 7;

        uint16_t bmp_offset = (uint16_t)((third << 11) | (line_in_char << 8) | (char_row << 5));
        uint16_t attr_row_offset = (uint16_t)(((y >> 3)) << 5);

        const uint8_t *bmp_line = spec_vram + bmp_offset;
        const uint8_t *attr_line = attr_base + attr_row_offset;

        // 32 character cells per line
        for (int col = 0; col < 32; col++) {
            uint8_t pixels = bmp_line[col];
            uint8_t attr = attr_line[col];

            uint8_t ink_idx = attr & 7;
            uint8_t paper_idx = (attr >> 3) & 7;
            bool bright = (attr & 0x40) != 0;
            bool flash = (attr & 0x80) != 0;

            if (flash && flash_state) {
                uint8_t tmp = ink_idx;
                ink_idx = paper_idx;
                paper_idx = tmp;
            }

            const uint8_t *pal = bright ? spec_to_tvc_bright : spec_to_tvc_normal;
            uint8_t ink_color = pal[ink_idx];
            uint8_t paper_color = pal[paper_idx];

            // 8 pixels in cell -> 4 destination bytes (2 pixels per byte)
            for (int b = 0; b < 4; b++) {
                uint8_t p0 = (pixels & (0x80 >> (b * 2))) ? ink_color : paper_color;
                uint8_t p1 = (pixels & (0x80 >> (b * 2 + 1))) ? ink_color : paper_color;
                *dst++ = (uint8_t)((p0 << 4) | p1);
            }
        }
    }

    // 3. Bottom Border: 24 lines of 128 bytes
    memset(tvc_fb + (216 * 128), b_byte, 24 * 128);
}
