#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/clocks.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/irq.h"

#include "spectrum/spectrum.h"
#include "spectrum/spectrum_ula.h"
#include "tvc_rom/tvc_boot_rom.h"

// Framebuffer: 256 x 240 pixels @ 4 bpp (128 bytes/line = 30720 bytes)
static uint8_t tvc_overlay_fb[30720] __attribute__((aligned(4)));

static spectrum_t spectrum;
static volatile bool emu_running = false;

// -----------------------------------------------------------------------------
// CORE 1: EMULATOR ENGINE
// -----------------------------------------------------------------------------
void core1_entry(void) {
    spectrum_init(&spectrum, tvc_overlay_fb);
    emu_running = true;

    while (1) {
        if (emu_running) {
            // Check for FIFO messages from Core 0 (e.g. keyboard row updates)
            while (multicore_fifo_rvalid()) {
                uint32_t msg = multicore_fifo_pop_blocking();
                uint8_t cmd = (uint8_t)(msg >> 24);
                uint8_t row = (uint8_t)(msg >> 8);
                uint8_t val = (uint8_t)msg;

                if (cmd == 1) { // KBD Update
                    spectrum_update_tvc_keyboard(&spectrum, row, val);
                } else if (cmd == 2) { // Reset
                    spectrum_reset(&spectrum);
                }
            }

            // Execute 1 frame (~20 ms of Z80 execution)
            spectrum_step_frame(&spectrum);

            // Synchronize with 50 Hz video frame (sleep remainder of 20 ms)
            sleep_us(100);
        } else {
            sleep_ms(10);
        }
    }
}

// -----------------------------------------------------------------------------
// CORE 0: TVC BUS HANDLER & DISPLAY
// -----------------------------------------------------------------------------
int main(void) {
    // 1. Initialize system clock to 200 MHz for rock-solid real-time bus processing
    set_sys_clock_khz(200000, true);

    stdio_init_all();

    // 2. Clear overlay buffer to black/transparent
    memset(tvc_overlay_fb, 0x88, sizeof(tvc_overlay_fb));

    // 3. Launch Emulator Engine on Core 1
    multicore_launch_core1(core1_entry);

    // 4. Main Core 0 loop (servicing TVC bus and overlay)
    while (1) {
        tight_loop_contents();
    }

    return 0;
}
