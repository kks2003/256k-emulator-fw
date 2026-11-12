#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/watchdog.h"
#include "hardware/structs/sio.h"

#include "version.h"
#include "spectrum/spectrum.h"
#include "spectrum/spectrum_ula.h"
#include "tvc_rom/tvc_boot_rom.h"
#include "tvc-overlay.pio.h"

// -----------------------------------------------------------------------------
// TVC256k++ HARDWARE PIN DEFINITIONS (WeAct Studio RP2350B REV2)
// -----------------------------------------------------------------------------
#define PIN_PSRAM_CS    0
#define PIN_EXPn        1
#define PIN_MREQ        2
#define PIN_P2          3
#define PIN_P3          4
#define PIN_RD          5
#define PIN_WR          6
#define PIN_SLOTn       7
#define PIN_IORQ        8
#define PIN_A0          9   // A0-A13: GPIO 9-22
#define PIN_RESET       23
#define PIN_INTn        24
#define PIN_LED         25
#define PIN_6M25        26
#define PIN_BORDER      27
#define PIN_HSYNC       28
#define PIN_VSYNC       29
#define PIN_D0          32  // D0-D7: GPIO 32-39
#define PIN_PHANTOM     40
#define PIN_EC3         41
#define PIN_EC2         42
#define PIN_EC1         43
#define PIN_EC0         44
#define PIN_EXTC        45

// Register definitions
#define REG_SYS_COMMAND       0x00
#define REG_SCREEN_VIDEOMODE  0xA0
#define REG_EMU_COMMAND       0xD0
#define REG_EMU_KBD_ROW       0xD1
#define REG_EMU_KBD_DATA      0xD2

// -----------------------------------------------------------------------------
// GLOBAL STATE & BUFFERS
// -----------------------------------------------------------------------------
// TVC Extension space: 8 KB (0x0000 - 0x17FF ROM, 0x1800 - 0x1FFF RAM)
static uint8_t tvc_rom_space[0x2000] __attribute__((aligned(4)));

// Framebuffer: 256 x 240 pixels @ 4 bpp (128 bytes/line = 30720 bytes)
static uint8_t tvc_overlay_fb[30720] __attribute__((aligned(4)));

// Double-buffered line buffer for DMA transfer to PIO (256 bytes per scanline)
static uint8_t line_buffer[2][256] __attribute__((aligned(4)));

// Fast nibble expansion lookup table (converts 1 byte [2x 4-bit pixels] to 2 bytes)
static uint16_t nibble_table[256];

// Lock-free keyboard matrix state updated by Z80 bus handler
static volatile uint8_t tvc_kbd_matrix[16];

static spectrum_t spectrum;
static volatile bool emu_running = false;
static volatile uint8_t video_mode = 0;  // Default to Mode 0 (TVC Native Display, overlay off)
static volatile uint8_t register_select = 0;
static volatile uint8_t register_kbd_row = 0;
static volatile bool core1_vsync_trigger = false;

static uint gfx_offset;
static absolute_time_t last_reset_time;

// -----------------------------------------------------------------------------
// HARDWARE TVC RESET HANDLER (PIO0_IRQ_0)
// -----------------------------------------------------------------------------
static void reset_handler(void) {
    uint64_t diff = absolute_time_diff_us(last_reset_time, get_absolute_time());
    if (diff > 1000000) { // More than 1s since last reset
        last_reset_time = get_absolute_time();
        video_mode = 0;
        emu_running = false;
        pio_sm_set_enabled(pio0, 0, false);
        pio_sm_set_pins64(pio0, 0, 1ull << PIN_EXTC);
        gpio_put(PIN_EXTC, 1);
        spectrum_reset(&spectrum);
    } else {
        // Double-tap reset within 1 second -> hardware reboot MCU
        watchdog_reboot(0, 0, 0);
    }
    pio_interrupt_clear(pio0, 0);
}

// -----------------------------------------------------------------------------
// BUS ACCESS HELPERS
// -----------------------------------------------------------------------------
static inline void set_data_out(uint8_t data) {
    sio_hw->gpio_hi_out = (uint32_t)data;
}

static inline void enable_data_bus(void) {
    sio_hw->gpio_hi_oe_set = 0xFF; // D0..D7
}

static inline void disable_data_bus(void) {
    sio_hw->gpio_hi_oe_clr = 0xFF; // D0..D7
}

static inline uint8_t get_data_in(void) {
    return (uint8_t)(sio_hw->gpio_hi_in & 0xFF);
}

// -----------------------------------------------------------------------------
// BUS INTERRUPT HANDLER (IO_IRQ_BANK0)
// -----------------------------------------------------------------------------
static void __not_in_flash_func(irq_handler_bus)(void) {
    uint32_t gpios = sio_hw->gpio_in;

    // 1. EXPn: TVC Reading / Writing Extension Memory ($C000 - $DFFF, 8 KB)
    if ((gpios & (1u << PIN_EXPn)) == 0) {
        uint16_t addr = (uint16_t)((gpios >> PIN_A0) & 0x1FFF);
        if ((gpios & (1u << PIN_RD)) == 0) {
            uint8_t data = tvc_rom_space[addr];
            set_data_out(data);
            enable_data_bus();
            gpio_acknowledge_irq(PIN_EXPn, GPIO_IRQ_EDGE_FALL);

            // Wait until RD goes HIGH
            while ((sio_hw->gpio_in & (1u << PIN_RD)) == 0) {
                tight_loop_contents();
            }
            disable_data_bus();
        } else if (addr >= 0x1800) {
            // Write to card RAM ($D800 - $DFFF)
            tvc_rom_space[addr] = get_data_in();
            gpio_acknowledge_irq(PIN_EXPn, GPIO_IRQ_EDGE_FALL);
        } else {
            gpio_acknowledge_irq(PIN_EXPn, GPIO_IRQ_EDGE_FALL);
        }
        return;
    }

    // 2. SLOTn: TVC accessing Slot I/O Ports ($10..$17, $20..$27, etc.)
    if ((gpios & (1u << PIN_SLOTn)) == 0) {
        uint8_t port_offset = (uint8_t)((gpios >> PIN_A0) & 0x07);

        if ((gpios & (1u << PIN_RD)) == 0) {
            // SLOT READ
            uint8_t data = 0;
            if ((port_offset & 0x03) == 0) {
                data = register_select;
            } else if ((port_offset & 0x03) == 1) {
                if (register_select == REG_SCREEN_VIDEOMODE) data = video_mode;
                else if (register_select == REG_EMU_COMMAND) data = emu_running ? 1 : 0;
            }
            set_data_out(data);
            enable_data_bus();
            gpio_acknowledge_irq(PIN_SLOTn, GPIO_IRQ_EDGE_FALL);
            while ((sio_hw->gpio_in & (1u << PIN_RD)) == 0) {
                tight_loop_contents();
            }
            disable_data_bus();
        } else {
            // SLOT WRITE
            uint8_t data = get_data_in();
            if ((port_offset & 0x03) == 0) {
                register_select = data;
            } else if ((port_offset & 0x03) == 1) {
                if (register_select == REG_SCREEN_VIDEOMODE) {
                    video_mode = data;
                } else if (register_select == REG_EMU_COMMAND) {
                    if (data == 1) {
                        emu_running = true;
                    } else if (data == 0) {
                        emu_running = false;
                    } else if (data == 2) {
                        multicore_fifo_push_blocking(2u << 24); // Reset emulator
                    }
                } else if (register_select == REG_EMU_KBD_ROW) {
                    register_kbd_row = data & 0x0F;
                } else if (register_select == REG_EMU_KBD_DATA) {
                    tvc_kbd_matrix[register_kbd_row] = data;
                }
            }
            gpio_acknowledge_irq(PIN_SLOTn, GPIO_IRQ_EDGE_FALL);
            gpio_xor_mask(1u << PIN_LED); // Activity blink
        }
    }
}

// -----------------------------------------------------------------------------
// CORE 1: EMULATOR ENGINE (ZX Spectrum 48K)
// -----------------------------------------------------------------------------
void core1_entry(void) {
    spectrum_init(&spectrum, tvc_overlay_fb);
    emu_running = false;

    while (1) {
        if (emu_running) {
            // Wait for 50 Hz VSYNC trigger from Core 0
            while (!core1_vsync_trigger && emu_running) {
                tight_loop_contents();
            }
            core1_vsync_trigger = false;

            // Check for FIFO messages (e.g. reset command)
            while (multicore_fifo_rvalid()) {
                uint32_t msg = multicore_fifo_pop_blocking();
                uint8_t cmd = (uint8_t)(msg >> 24);
                if (cmd == 2) {
                    spectrum_reset(&spectrum);
                }
            }

            // Update TVC keyboard matrix from shared memory (non-blocking!)
            for (int r = 0; r < 10; r++) {
                spectrum_update_tvc_keyboard(&spectrum, (uint8_t)r, tvc_kbd_matrix[r]);
            }

            // Step 1 full Spectrum frame (69,888 cycles @ 3.5 MHz = 20ms)
            spectrum_step_frame(&spectrum);
        } else {
            sleep_ms(10);
        }
    }
}

// -----------------------------------------------------------------------------
// CORE 0: INITIALIZATION & OVERLAY DISPLAY ENGINE
// -----------------------------------------------------------------------------
static void init_tables(void) {
    for (int i = 0; i < 256; i++) {
        uint8_t p0 = (uint8_t)((i >> 4) & 0x0F);
        uint8_t p1 = (uint8_t)(i & 0x0F);
        nibble_table[i] = (uint16_t)(p0 | (p1 << 8));
    }
}

static inline void transfer_line_dma(const uint8_t *line) {
    while (dma_channel_is_busy(0)) {
        tight_loop_contents();
    }
    pio_sm_put_blocking(pio0, 0, 255); // 256 pixels
    dma_channel_set_read_addr(0, line, true);
}

static void prepare_for_start_gfx_pio(void) {
    pio_sm_set_enabled(pio0, 0, false);
    if (dma_channel_is_busy(0)) {
        dma_channel_abort(0);
    }
    while (dma_channel_is_busy(0)) {
        tight_loop_contents();
    }
    pio_sm_clear_fifos(pio0, 0);
    pio_sm_restart(pio0, 0);
    pio_sm_exec(pio0, 0, pio_encode_jmp(gfx_offset));
    pio_sm_set_enabled(pio0, 0, true);
    pio_sm_put_blocking(pio0, 0, 0x19750605); // Satisfies initial 'out NULL, 32'
}

int main(void) {
    // 1. Voltage & System Clock: 336 MHz @ 1.25V (Official TVC256k++ config)
    vreg_set_voltage(VREG_VOLTAGE_1_25);
    sleep_ms(10);
    set_sys_clock_khz(336000, true);

    // 2. Initialize LED
    gpio_init(PIN_LED);
    gpio_set_dir(PIN_LED, GPIO_OUT);
    gpio_put(PIN_LED, 1);

    // 3. Initialize TVC Bus GPIOs
    const uint bus_inputs[] = {
        PIN_EXPn, PIN_MREQ, PIN_P2, PIN_P3, PIN_RD, PIN_WR, PIN_SLOTn, PIN_IORQ,
        PIN_RESET, PIN_6M25, PIN_BORDER, PIN_HSYNC, PIN_VSYNC
    };
    for (size_t i = 0; i < sizeof(bus_inputs) / sizeof(bus_inputs[0]); i++) {
        gpio_init(bus_inputs[i]);
        gpio_set_dir(bus_inputs[i], GPIO_IN);
    }

    // Address pins: A0..A13 (GPIO 9..22)
    for (int pin = PIN_A0; pin <= PIN_A0 + 13; pin++) {
        gpio_init(pin);
        gpio_set_dir(pin, GPIO_IN);
    }

    // Data pins: D0..D7 (GPIO 32..39)
    for (int pin = PIN_D0; pin < PIN_D0 + 8; pin++) {
        gpio_init(pin);
        gpio_set_dir(pin, GPIO_IN);
        gpio_set_drive_strength(pin, GPIO_DRIVE_STRENGTH_12MA);
        gpio_set_slew_rate(pin, GPIO_SLEW_RATE_FAST);
    }

    // PHANTOM pin
    gpio_init(PIN_PHANTOM);
    gpio_set_dir(PIN_PHANTOM, GPIO_IN);

    // EXTC pin (GPIO 45): Default HIGH (1 = TRANSPARENT, TVC native display visible!)
    gpio_init(PIN_EXTC);
    gpio_set_dir(PIN_EXTC, GPIO_OUT);
    gpio_put(PIN_EXTC, 1);

    // Copy TVC boot ROM to extension memory buffer & clear matrix
    memcpy(tvc_rom_space, tvc_boot_rom, sizeof(tvc_boot_rom));
    memset((void *)tvc_kbd_matrix, 0, sizeof(tvc_kbd_matrix));

    // 4. Register Bus Interrupt Handler
    irq_set_exclusive_handler(IO_IRQ_BANK0, irq_handler_bus);
    gpio_set_irq_enabled(PIN_EXPn, GPIO_IRQ_EDGE_FALL, true);
    gpio_set_irq_enabled(PIN_SLOTn, GPIO_IRQ_EDGE_FALL, true);
    irq_set_priority(IO_IRQ_BANK0, 0x00);
    irq_set_enabled(IO_IRQ_BANK0, true);

    // 5. Initialize Precomputed Tables & Framebuffer
    init_tables();
    memset(tvc_overlay_fb, 0x00, sizeof(tvc_overlay_fb));

    // 6. Initialize Overlay PIO
    pio_set_gpio_base(pio0, 16);
    gfx_offset = pio_add_program(pio0, &draw_overlay_new_program);
    draw_overlay_new_program_init(pio0, 0, gfx_offset, PIN_6M25, PIN_EC3);
    pio_sm_set_pins64(pio0, 0, 1ull << PIN_EXTC); // EXTC = 1 (transparent)
    pio_sm_set_enabled(pio0, 0, false); // Disabled until TVC sets video_mode != 0

    // 7. Initialize Hardware Reset Program on PIO0 SM 1
    uint reset_offset = pio_add_program(pio0, &reset_rp2350_program);
    reset_rp2350_program_init(pio0, 1, reset_offset, PIN_RESET);
    pio_sm_set_pins(pio0, 1, PIN_RESET);
    pio_set_irq0_source_enabled(pio0, pis_interrupt0, true);
    irq_set_exclusive_handler(PIO0_IRQ_0, reset_handler);
    irq_set_enabled(PIO0_IRQ_0, true);
    pio_sm_set_enabled(pio0, 1, true);

    // 8. Initialize DMA Channel 0 for Scanline Output
    dma_channel_config dma_cfg = dma_channel_get_default_config(0);
    channel_config_set_read_increment(&dma_cfg, true);
    channel_config_set_write_increment(&dma_cfg, false);
    channel_config_set_dreq(&dma_cfg, pio_get_dreq(pio0, 0, true));
    channel_config_set_transfer_data_size(&dma_cfg, DMA_SIZE_32);
    dma_channel_configure(0, &dma_cfg, &pio0->txf[0], NULL, 64, false);

    // 9. Launch Spectrum Engine on Core 1
    multicore_launch_core1(core1_entry);

    // Wait until TVC reset is released on boot
    while (gpio_get(PIN_RESET) == 0) { tight_loop_contents(); }
    last_reset_time = get_absolute_time();

    // 10. Main Overlay Video Loop on Core 0
    bool overlay_active = false;

    while (1) {
        while (gpio_get(PIN_RESET) == 0) { tight_loop_contents(); }

        if (video_mode == 0) {
            // Mode 0: TVC native display active, overlay disabled
            if (overlay_active) {
                pio_sm_set_enabled(pio0, 0, false);
                pio_sm_set_pins64(pio0, 0, 1ull << PIN_EXTC);
                gpio_put(PIN_EXTC, 1);
                overlay_active = false;
            }
            sleep_ms(1);
            continue;
        }

        if (!overlay_active) {
            prepare_for_start_gfx_pio();
            overlay_active = true;
        }

        // 1. Wait for TVC VSYNC pulse trailing edge (start of vertical retrace)
        while ((sio_hw->gpio_in & (1u << PIN_VSYNC)) != 0) { tight_loop_contents(); }
        while ((sio_hw->gpio_in & (1u << PIN_VSYNC)) == 0) { tight_loop_contents(); }

        // Trigger Core 1 for exactly 1 Spectrum frame
        core1_vsync_trigger = true;

        // 2. Line 0: Pre-render and arm DMA BEFORE active BORDER begins
        const uint8_t *src0 = &tvc_overlay_fb[0];
        uint16_t *dst0 = (uint16_t *)line_buffer[0];
        for (int i = 0; i < 128; i++) {
            dst0[i] = nibble_table[src0[i]];
        }
        transfer_line_dma(line_buffer[0]);

        // Wait for line 0 active border to begin (BORDER goes HIGH)
        while ((sio_hw->gpio_in & (1u << PIN_BORDER)) == 0) { tight_loop_contents(); }

        // 3. Lines 1 to 239: Pipelined rendering
        for (int y = 1; y < 240; y++) {
            int buf_idx = y & 1;
            const uint8_t *src = &tvc_overlay_fb[y * 128];
            uint16_t *dst = (uint16_t *)line_buffer[buf_idx];

            for (int i = 0; i < 128; i++) {
                dst[i] = nibble_table[src[i]];
            }

            // Arm DMA with line y while line y-1 is currently displaying on TV
            transfer_line_dma(line_buffer[buf_idx]);

            // Wait for line y-1 active border to finish (right edge)
            while ((sio_hw->gpio_in & (1u << PIN_BORDER)) != 0) { tight_loop_contents(); }

            // Wait for line y active border to begin (left edge)
            while ((sio_hw->gpio_in & (1u << PIN_BORDER)) == 0) { tight_loop_contents(); }
        }

        // Wait for last line to finish active display
        while ((sio_hw->gpio_in & (1u << PIN_BORDER)) != 0) { tight_loop_contents(); }
    }

    return 0;
}
