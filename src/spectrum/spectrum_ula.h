#ifndef SPECTRUM_ULA_H
#define SPECTRUM_ULA_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Spectrum Palette mapped to TVC 16-color overlay palette
extern const uint8_t spec_to_tvc_normal[8];
extern const uint8_t spec_to_tvc_bright[8];

/**
 * Render complete 256x192 Spectrum screen + borders to TVC256k++ 256x240 framebuffer.
 *
 * @param spec_vram Pointer to Spectrum 6912-byte VRAM (6144 bitmap + 768 attributes)
 * @param border_color Spectrum border color (0..7)
 * @param flash_state Current flash phase (toggled every ~16-32 frames)
 * @param tvc_framebuffer Destination TVC overlay buffer (256x240, 128 bytes per line)
 */
void spectrum_ula_render_frame(const uint8_t *spec_vram,
                               uint8_t border_color,
                               bool flash_state,
                               uint8_t *tvc_framebuffer);

#ifdef __cplusplus
}
#endif

#endif // SPECTRUM_ULA_H
