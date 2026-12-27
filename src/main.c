#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/structs/sio.h"
#include "hardware/pwm.h"
#include "hardware/watchdog.h"
#include "hardware/structs/bus_ctrl.h"

#include "version.h"
#include "usb_host.h"
#include "commander.h"
#include "cartsave.h"
#include "fw_select.h"
#include "gameboy.h"
#include "primo/primo.h"
#include "ht1080z/ht1080z.h"
#include "sg1000/sg1000.h"
#include "coleco/coleco.h"
#include "msx/msx.h"
#include "sms/sms.h"
#include "jupace/jupace.h"
#include "cpc/cpc.h"
#include "nes/nes.h"
#include "a2600/a2600.h"
#include "zx81/zx81.h"
#include "hbf/hbf.h"
#include "hbf/disk_mode.h"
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
#define PIN_SOUND_LO    46
#define PIN_SOUND_HI    47

// Audio DMA & PWM Subsystem (44.1 kHz, 16-bit stereo PWM DAC)
#define AUDIO_SAMPLE_RATE       44100
#define AUDIO_SAMPLES_PER_FRAME 882 // 44100 / 50
#define AUDIO_DMA_CHAN          2
#define AUDIO_TIMER_NUM         0

static uint32_t audio_buffers[2][AUDIO_SAMPLES_PER_FRAME] __attribute__((aligned(4)));

// Continuous playback: the DMA plays this ring forever (endless transfer,
// read address ring); every TVC frame the 882 samples rendered in the
// previous frame are copied ahead of the read position. The DMA timer rate
// follows the TVC frame rate (50.08 Hz, not 50), so the ring never runs dry
// or overflows: no restart (and no click) at every frame.
#define AUDIO_RING_LEN    4096u                    // samples (16 kB, power of two)
#define AUDIO_RING_BITS   14                       // log2 of the ring size in bytes
#define AUDIO_RING_TARGET (2u * AUDIO_SAMPLES_PER_FRAME)   // buffered after a write (~40 ms)
#define AUDIO_TIMER_DEN   7619                     // 336 MHz / 7619 = 44.1 kHz
static uint32_t audio_ring[AUDIO_RING_LEN] __attribute__((aligned(AUDIO_RING_LEN * 4)));
static uint32_t audio_ring_wpos;
static bool audio_ring_running = false;
static dma_channel_config audio_dma_cfg;
static volatile uint8_t audio_play_buf_idx = 0;
static volatile uint8_t audio_render_buf_idx = 1;
static uint audio_pwm_slice;

// Register definitions
#define REG_SYS_COMMAND       0x00
#define REG_SCREEN_VIDEOMODE  0xA0
#define REG_EMU_COMMAND       0xD0
#define REG_FW_SLOTS          0xD8 // read: bit n = firmware slot n holds a valid image
#define REG_FW_DIAG           0xD9 // 0xD9..0xDB read: last firmware switch (fw_select.h)
#define REG_DISK_MODE         0xDC // read: 1 = disks ready; write: become the disk card (hbf/disk_mode.h)
#define REG_EMU_KBD_BASE      0xE0 // 0xE0..0xE9: Direct 10 keyboard matrix rows (Row 0..9)

// -----------------------------------------------------------------------------
// GLOBAL STATE & BUFFERS
// -----------------------------------------------------------------------------
// TVC Extension space: 8 KB (0x0000 - 0x17FF ROM, 0x1800 - 0x1FFF RAM)
static uint8_t tvc_rom_space[0x2000] __attribute__((aligned(4)));

// Double Framebuffer: 256 x 240 pixels @ 4 bpp (128 bytes/line = 30720 bytes)
// Buffer 0 and Buffer 1 allow zero-tearing double buffering:
// Core 0 renders to back buffer; Core 1 displays front buffer via PIO DMA.
static uint8_t tvc_overlay_fb[2][30720] __attribute__((aligned(4)));
static volatile uint8_t fb_display_idx = 0; // Read by Core 1 video loop
static volatile uint8_t fb_render_idx  = 1; // Written by Core 0 Spectrum engine

// Double-buffered line buffer for DMA transfer to PIO (256 bytes per scanline)
// and the nibble expansion table (1 byte = 2 pixels -> 2 bytes). Both live in
// the SCRATCH_X bank, used only by Core 1 (and its stack): in the main SRAM
// the emulators' heavy traffic on the same banks delayed the low-priority
// video DMA, and the overlay stayed black (seen on the real card when the
// build layout put line_buffer next to the machine RAM).
static uint8_t __scratch_x("overlay_lines") line_buffer[2][256] __attribute__((aligned(4)));
static uint16_t __scratch_x("overlay_nibbles") nibble_table[256];

// Lock-free keyboard matrix state updated by Z80 bus handler
static volatile uint8_t tvc_kbd_matrix[16];

static spectrum_t spectrum;
static volatile bool emu_running = false;
static volatile uint8_t video_mode = 0;  // Default to Mode 0 (TVC Native Display, overlay off)
static volatile uint8_t register_select = 0;
static volatile uint8_t register_kbd_row = 0;
static volatile bool core0_vsync_trigger = false;

// Emulator command written by the TVC (REG_EMU_COMMAND). The bus IRQ only
// records it here; Core 0's main loop does the actual (slow) work, so the
// IRQ always returns within a single Z80 bus cycle.
#define EMU_CMD_NONE 0xFF
static volatile uint8_t pending_emu_cmd = EMU_CMD_NONE;
static volatile uint8_t pending_boot_slot = 0;   // firmware slot to switch to

// Valid firmware slots (bit n = slot n), checked once at boot (fw_select.h)
static volatile uint8_t fw_slots_valid = 0;

// Which emulator runs while emu_running (Core 0 only)
typedef enum { EMU_KIND_SPECTRUM = 0, EMU_KIND_GAMEBOY, EMU_KIND_PRIMO, EMU_KIND_HT1080Z, EMU_KIND_SG1000, EMU_KIND_COLECO, EMU_KIND_MSX, EMU_KIND_SMS, EMU_KIND_JUPACE, EMU_KIND_CPC, EMU_KIND_NES, EMU_KIND_A2600, EMU_KIND_ZX81, EMU_KIND_DISK } emu_kind_t;
static emu_kind_t emu_kind = EMU_KIND_SPECTRUM;

static uint gfx_offset;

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
// BUS & HARDWARE RESET INTERRUPT HANDLER (IO_IRQ_BANK0 on Core 0)
// -----------------------------------------------------------------------------

// The WR line goes low in the TVC's writes: seen in the menu, before the disk mode
static volatile bool wr_line_works = false;

// Disk mode. Not every access without RD is a write: a refresh cycle (address I:R)
// selects the window too when I points into it, as with VT-DOS, and so may an
// interrupt acknowledge select a port. Those would overwrite the disk card's RAM or
// registers, so RD or WR is waited for; neither comes in them.
static void __not_in_flash_func(disk_mode_bus)(uint32_t gpios) {
    const bool memory = (gpios & (1u << PIN_EXPn)) == 0;
    const uint pin = memory ? PIN_EXPn : PIN_SLOTn;
    const uint32_t addr = gpios >> PIN_A0;
    gpio_acknowledge_irq(pin, GPIO_IRQ_EDGE_FALL);
    if (gpios & (1u << pin)) return;
    while (wr_line_works && (gpios & (1u << PIN_RD)) && (gpios & (1u << PIN_WR))) {
        gpios = sio_hw->gpio_in;
        if (gpios & (1u << pin)) return;            // over: no data in this cycle
    }
    if ((gpios & (1u << PIN_RD)) == 0) {
        set_data_out(memory ? hbf_mem_read(addr & 0x1FFF) : hbf_io_read(addr & 0x0F));
        enable_data_bus();
        while ((sio_hw->gpio_in & (1u << PIN_RD)) == 0) {
            tight_loop_contents();
        }
        disable_data_bus();
    } else if (memory) {
        hbf_mem_write(addr & 0x1FFF, get_data_in());
    } else {
        hbf_io_write(addr & 0x0F, get_data_in());
        if (hbf.leave) {                            // back to the menu
            hbf.leave = false;
            register_select = 0;
            disk_mode_ready = false;
            disk_mode_active = false;
        }
        gpio_xor_mask(1u << PIN_LED);               // activity
    }
}

static void __not_in_flash_func(irq_handler_bus)(void) {
    uint32_t gpios = sio_hw->gpio_in;
    if (disk_mode_active) {
        disk_mode_bus(gpios);
        return;
    }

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

    // 3. SLOTn: TVC accessing Slot I/O Ports ($10..$17, $20..$27, etc.)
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
                else if (register_select == REG_FW_SLOTS) data = fw_slots_valid;
                else if (register_select >= REG_FW_DIAG && register_select < REG_FW_DIAG + 3)
                    data = fw_select_diag[register_select - REG_FW_DIAG];
                else if (register_select == REG_DISK_MODE) data = disk_mode_ready ? 1 : 0;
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
            if ((sio_hw->gpio_in & ((1u << PIN_WR) | (1u << PIN_SLOTn))) == 0) wr_line_works = true;
            if ((port_offset & 0x03) == 0) {
                register_select = data;
            } else if ((port_offset & 0x03) == 1) {
                if (register_select == REG_SCREEN_VIDEOMODE) {
                    video_mode = data;
                } else if (register_select == REG_EMU_COMMAND) {
                    // Deferred: a firmware switch to Core 1's main loop, all
                    // else to Core 0 (see process_emu_command)
                    if (data > EMU_CMD_BOOT_SLOT_BASE && data < EMU_CMD_BOOT_SLOT_BASE + FW_SLOT_COUNT) {
                        pending_boot_slot = data - EMU_CMD_BOOT_SLOT_BASE;
                    } else {
                        pending_emu_cmd = data;
                    }
                } else if (register_select == REG_DISK_MODE) {
                    if (disk_mode_ready) {
                        video_mode = 0;
                        disk_mode_active = true;
                    }
                } else if (register_select >= REG_EMU_KBD_BASE && register_select < (REG_EMU_KBD_BASE + 10)) {
                    tvc_kbd_matrix[register_select - REG_EMU_KBD_BASE] = data;
                }
            }
            gpio_acknowledge_irq(PIN_SLOTn, GPIO_IRQ_EDGE_FALL);
            gpio_xor_mask(1u << PIN_LED); // Activity blink
        }
    }
}

static void init_sound_hardware(void) {
    audio_pwm_slice = pwm_gpio_to_slice_num(PIN_SOUND_LO);
    gpio_set_function(PIN_SOUND_LO, GPIO_FUNC_PWM);
    gpio_set_function(PIN_SOUND_HI, GPIO_FUNC_PWM);

    pwm_config cfg = pwm_get_default_config();
    pwm_config_set_wrap(&cfg, 255);
    pwm_config_set_clkdiv(&cfg, 1.0f);
    pwm_init(audio_pwm_slice, &cfg, true);

    pwm_set_gpio_level(PIN_SOUND_LO, 128);
    pwm_set_gpio_level(PIN_SOUND_HI, 128);

    uint32_t silent_sample = (128 << 16) | 128;
    for (int i = 0; i < AUDIO_SAMPLES_PER_FRAME; i++) {
        audio_buffers[0][i] = silent_sample;
        audio_buffers[1][i] = silent_sample;
    }

    // DMA Timer 0: 44,100 Hz at sys_clock 336 MHz (fine-tuned at run time)
    dma_timer_set_fraction(AUDIO_TIMER_NUM, 1, AUDIO_TIMER_DEN);

    // Audio DMA: ring buffer -> PWM CC register, endless (see audio_ring)
    audio_dma_cfg = dma_channel_get_default_config(AUDIO_DMA_CHAN);
    channel_config_set_read_increment(&audio_dma_cfg, true);
    channel_config_set_write_increment(&audio_dma_cfg, false);
    channel_config_set_ring(&audio_dma_cfg, false, AUDIO_RING_BITS);
    channel_config_set_dreq(&audio_dma_cfg, dma_get_timer_dreq(AUDIO_TIMER_NUM));
    channel_config_set_transfer_data_size(&audio_dma_cfg, DMA_SIZE_32);
}

static void audio_ring_start(void) {
    for (uint32_t i = 0; i < AUDIO_RING_LEN; i++) audio_ring[i] = (128u << 16) | 128u;
    audio_ring_wpos = AUDIO_RING_TARGET - AUDIO_SAMPLES_PER_FRAME;   // silence ahead
    dma_timer_set_fraction(AUDIO_TIMER_NUM, 1, AUDIO_TIMER_DEN);
    dma_channel_configure(AUDIO_DMA_CHAN, &audio_dma_cfg, &pwm_hw->slice[audio_pwm_slice].cc,
                          audio_ring, dma_encode_endless_transfer_count(), true);
    audio_ring_running = true;
}

static inline uint32_t audio_ring_rpos(void) {
    return (uint32_t)(dma_hw->ch[AUDIO_DMA_CHAN].read_addr - (uintptr_t)audio_ring) / 4u & (AUDIO_RING_LEN - 1);
}

// Queue one TVC frame (882 samples) and steer the playback rate
static void audio_ring_push(const uint32_t *frame) {
    if (!audio_ring_running) audio_ring_start();
    uint32_t r = audio_ring_rpos();
    uint32_t fill = (audio_ring_wpos - r) & (AUDIO_RING_LEN - 1);
    if (fill < AUDIO_SAMPLES_PER_FRAME / 2 || fill > AUDIO_RING_LEN - 2 * AUDIO_SAMPLES_PER_FRAME) {
        // ran dry or too far ahead (start, a long pause): jump back on track
        audio_ring_wpos = (r + AUDIO_RING_TARGET - AUDIO_SAMPLES_PER_FRAME) & (AUDIO_RING_LEN - 1);
        fill = AUDIO_RING_TARGET - AUDIO_SAMPLES_PER_FRAME;
    }
    for (uint32_t i = 0; i < AUDIO_SAMPLES_PER_FRAME; i++) {
        audio_ring[(audio_ring_wpos + i) & (AUDIO_RING_LEN - 1)] = frame[i];
    }
    audio_ring_wpos = (audio_ring_wpos + AUDIO_SAMPLES_PER_FRAME) & (AUDIO_RING_LEN - 1);
    fill += AUDIO_SAMPLES_PER_FRAME;
    // more buffered than the target: play a little faster (smaller divider)
    int32_t den = AUDIO_TIMER_DEN - ((int32_t)fill - (int32_t)AUDIO_RING_TARGET) / 16;
    if (den < AUDIO_TIMER_DEN - 60) den = AUDIO_TIMER_DEN - 60;     // within +-0.8 %
    if (den > AUDIO_TIMER_DEN + 60) den = AUDIO_TIMER_DEN + 60;
    dma_timer_set_fraction(AUDIO_TIMER_NUM, 1, (uint16_t)den);
}

// -----------------------------------------------------------------------------
// CORE 1: DEDICATED OVERLAY VIDEO DISPLAY ENGINE (NO INTERRUPTS!)
// -----------------------------------------------------------------------------
// Running video display on Core 1 without interrupts ensures zero jitter,
// perfect horizontal line synchronization, and rock-solid video output.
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


// Core 0 stopped (no heartbeat for ~4 s) while the overlay is on: the picture
// would stay black without a word. Core 1 writes a line over it: the step
// Core 0 was at (core0_stage) and, after a CPU fault, the fault address.
// Core 0 does not touch the framebuffer any more, so there is no conflict.
#define STALL_FRAMES 200
enum {
    STAGE_START = 0x01, STAGE_WAIT_RESET = 0x02, STAGE_USB_INIT = 0x03, STAGE_PSRAM = 0x04,
    STAGE_IDLE = 0x10, STAGE_COMMAND = 0x11, STAGE_USB = 0x12, STAGE_AUDIO = 0x13,
    STAGE_COMMANDER = 0x14, STAGE_RENDER = 0x15, STAGE_EMULATOR = 0x16
};
static volatile uint8_t core0_stage = STAGE_START;
static volatile uint32_t fault_pc = 0;

static void __not_in_flash_func(stall_char)(uint8_t *fb, int col, uint8_t c) {
    // 3x5 glyphs, 15 bits each: 0-9 A-F, then H (16), I (17), space (18)
    static const uint16_t glyphs[19] = {
        0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF,
        0x7BED, 0x6BAE, 0x7927, 0x6B6E, 0x79A7, 0x79A4, 0x5BED, 0x7497, 0x0000
    };
    uint16_t g = glyphs[c < 19 ? c : 18];
    for (int y = 0; y < 14; y++) {              // 2x size, one row of margin
        uint8_t *dst = &fb[(112 + y) * 128 + 8 + col * 4];
        int row = (y >= 2 && y < 12) ? (y - 2) / 2 : -1;
        for (int x = 0; x < 4; x++) {           // one byte = 2 pixels
            bool on = row >= 0 && x < 3 && (g & (0x4000u >> (row * 3 + x)));
            dst[x] = on ? 0xFF : 0x44;          // white on red
        }
    }
}

static void __not_in_flash_func(draw_core0_stall)(uint8_t *fb) {
    int col = 0;
    static const uint8_t label[5] = { 16, 17, 0xB, 0xA, 18 };   // "HIBA "
    for (int i = 0; i < 5; i++) stall_char(fb, col++, label[i]);
    uint8_t stage = core0_stage;
    stall_char(fb, col++, stage >> 4);
    stall_char(fb, col++, stage & 15);
    uint32_t pc = fault_pc;
    if (pc) {
        stall_char(fb, col++, 18);
        for (int s = 28; s >= 0; s -= 4) stall_char(fb, col++, (pc >> s) & 15);
    }
}

// CPU fault: keep the address of the faulting instruction for the message.
static void __not_in_flash_func(__attribute__((used)) fault_record)(uint32_t *frame) {
    fault_pc = frame[6];
    while (1) tight_loop_contents();
}

void __attribute__((naked)) __not_in_flash_func(isr_hardfault)(void) {
    __asm volatile("tst lr, #4\n ite eq\n mrseq r0, msp\n mrsne r0, psp\n b fault_record\n");
}

void core1_video_entry(void) {
    bool overlay_active = false;
    uint32_t last_heartbeat = 0;
    uint32_t still_frames = 0;

    // TVC bus handling lives on Core 1, next to the video loop (same split as
    // the original TVC256k++ firmware). Core 0 runs USB (pico-pio-usb), which
    // disables interrupts for every USB packet, including the 1 ms SOF; on the
    // same core that made the card miss Z80 ROM fetches and crash the TVC.
    bus_ctrl_hw->priority = BUSCTRL_BUS_PRIORITY_PROC1_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;

    irq_set_exclusive_handler(IO_IRQ_BANK0, irq_handler_bus);
    gpio_set_irq_enabled(PIN_EXPn, GPIO_IRQ_EDGE_FALL, true);
    gpio_set_irq_enabled(PIN_SLOTn, GPIO_IRQ_EDGE_FALL, true);
    irq_set_priority(IO_IRQ_BANK0, 0x00);
    irq_set_enabled(IO_IRQ_BANK0, true);

    while (1) {
        if (video_mode == 0) {
            // Mode 0: TVC native display active, overlay disabled
            if (overlay_active) {
                pio_sm_set_enabled(pio0, 0, false);
                pio_sm_set_pins64(pio0, 0, 1ull << PIN_EXTC);
                gpio_put(PIN_EXTC, 1);
                overlay_active = false;
            }
            still_frames = 0;
            // Switch to another firmware image (e.g. the original TVC256k++
            // firmware). Done here, so that it works even if Core 0 is busy
            // with the pendrive or has stopped. The TVC waits in its own RAM
            // meanwhile, then does a cold reset so the new firmware's card
            // init runs. An empty slot: stay in this firmware.
            uint8_t slot = pending_boot_slot;
            if (slot) {
                pending_boot_slot = 0;
                if (fw_slots_valid & (1u << slot)) fw_select_reboot_into(slot);
            }
            sleep_ms(1);
            continue;
        }

        if (!overlay_active) {
            prepare_for_start_gfx_pio();
            overlay_active = true;
        }

        // 1. Wait for TVC VSYNC pulse (falling edge then rising edge)
        while ((sio_hw->gpio_in & (1u << PIN_VSYNC)) != 0) { tight_loop_contents(); }
        while ((sio_hw->gpio_in & (1u << PIN_VSYNC)) == 0) { tight_loop_contents(); }

        // Trigger Core 0 for 50 Hz frame calculation
        core0_vsync_trigger = true;

        // Display current front buffer
        uint8_t disp_idx = fb_display_idx;
        const uint8_t *fb = tvc_overlay_fb[disp_idx];

        if (core0_heartbeat != last_heartbeat) {
            last_heartbeat = core0_heartbeat;
            still_frames = 0;
        } else if (++still_frames == STALL_FRAMES) {
            draw_core0_stall(tvc_overlay_fb[disp_idx]);
        }

        // 2. Line 0: Pre-render and arm DMA BEFORE active BORDER begins
        const uint8_t *src0 = &fb[0];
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
            const uint8_t *src = &fb[y * 128];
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
}

// -----------------------------------------------------------------------------
// CORE 0: INITIALIZATION & SPECTRUM EMULATOR ENGINE
// -----------------------------------------------------------------------------
static void init_tables(void) {
    for (int i = 0; i < 256; i++) {
        uint8_t p0 = (uint8_t)((i >> 4) & 0x0F);
        uint8_t p1 = (uint8_t)(i & 0x0F);
        nibble_table[i] = (uint16_t)(p0 | (p1 << 8));
    }
}

static void stop_audio(void) {
    if (dma_channel_is_busy(AUDIO_DMA_CHAN)) {
        dma_channel_abort(AUDIO_DMA_CHAN);
    }
    audio_ring_running = false;
    pwm_set_gpio_level(PIN_SOUND_LO, 128);
    pwm_set_gpio_level(PIN_SOUND_HI, 128);
}

// The emulators share the machine RAM (emu_mem.h): the Spectrum is set up
// from scratch (ROM included) whenever it is started.
static void restart_spectrum_model(spectrum_model_t model) {
    commander_forget_title();
    spectrum.audio_render_buf = audio_buffers[audio_render_buf_idx];
    spectrum_init_model(&spectrum, tvc_overlay_fb[fb_render_idx], model);
}

static void restart_spectrum(void) {
    restart_spectrum_model(SPECTRUM_48K);
}

static void fill_silence(uint32_t *buf) {
    for (int i = 0; i < AUDIO_SAMPLES_PER_FRAME; i++) buf[i] = (128u << 16) | 128u;
}

// Executes the command the TVC wrote to REG_EMU_COMMAND (runs on Core 0).
static void process_emu_command(void) {
    uint8_t cmd = pending_emu_cmd;
    if (cmd == EMU_CMD_NONE) return;
    pending_emu_cmd = EMU_CMD_NONE;
    cartsave_flush();       // battery RAM of the machine that is left

    switch (cmd) {
        case 0: // Stop
            emu_running = false;
            disk_mode_ready = false;
            commander_close();
            stop_audio();
            break;
        case 1: // ZX Spectrum 48K BASIC
            emu_kind = EMU_KIND_SPECTRUM;
            restart_spectrum();
            commander_close();
            emu_running = true;
            break;
        case 4: { // Sinclair ZX81 (ROM from the pendrive, see zx81/zx81.h)
            emu_kind = EMU_KIND_ZX81;
            commander_close();
            const char *err = zx81_start(tvc_overlay_fb[0], tvc_overlay_fb[1]);
            if (err) {
                commander_open_mode(COMMANDER_MODE_ZX81);
                commander_set_status(err);
            }
            emu_running = true;
            break;
        }
        case 6: { // Microkey Primo (ROM from the pendrive, see primo/primo.h)
            emu_kind = EMU_KIND_PRIMO;
            const char *err = primo_start(tvc_overlay_fb[0], tvc_overlay_fb[1]);
            commander_close();
            if (err) {
                commander_open_mode(COMMANDER_MODE_PRIMO);
                commander_set_status(err);
            }
            emu_running = true;
            break;
        }
        case 10: { // ColecoVision (BIOS and cartridge from the pendrive)
            emu_kind = EMU_KIND_COLECO;
            commander_close();
            const char *err = coleco_start(tvc_overlay_fb[0], tvc_overlay_fb[1]);
            if (err) {
                commander_open_mode(COMMANDER_MODE_COLECO);
                commander_set_status(err);
            }
            emu_running = true;
            break;
        }
        case 11: // MSX1 with C-BIOS (cartridge from the pendrive)
            emu_kind = EMU_KIND_MSX;
            commander_close();
            msx_start(tvc_overlay_fb[0], tvc_overlay_fb[1]);
            emu_running = true;
            break;
        case 15: { // Amstrad CPC 6128 (ROMs from the pendrive, see cpc/cpc.h)
            emu_kind = EMU_KIND_CPC;
            commander_close();
            const char *err = cpc_start(tvc_overlay_fb[0], tvc_overlay_fb[1]);
            if (err) {
                commander_open_mode(COMMANDER_MODE_CPC);
                commander_set_status(err);
            }
            emu_running = true;
            break;
        }
        case 14: { // Jupiter Ace (ROM from the pendrive, see jupace/jupace.h)
            emu_kind = EMU_KIND_JUPACE;
            commander_close();
            const char *err = jupace_start(tvc_overlay_fb[0], tvc_overlay_fb[1]);
            if (err) {
                commander_open_mode(COMMANDER_MODE_JUPACE);
                commander_set_status(err);
            }
            emu_running = true;
            break;
        }
        case 12: // Sega Master System (cartridge from the pendrive)
        case 13: // Sega Game Gear
            emu_kind = EMU_KIND_SMS;
            commander_close();
            if (sms_start(cmd == 13, tvc_overlay_fb[0], tvc_overlay_fb[1]) != NULL) {
                commander_open_mode(cmd == 13 ? COMMANDER_MODE_GG : COMMANDER_MODE_SMS);
            }
            emu_running = true;
            break;
        case 2: // Nintendo NES (cartridge from the pendrive)
            emu_kind = EMU_KIND_NES;
            commander_close();
            if (nes_start(tvc_overlay_fb[0], tvc_overlay_fb[1]) != NULL) {
                commander_open_mode(COMMANDER_MODE_NES);
            }
            emu_running = true;
            break;
        case 3: // Atari 2600 (cartridge from the pendrive)
            emu_kind = EMU_KIND_A2600;
            commander_close();
            if (a2600_start(tvc_overlay_fb[0], tvc_overlay_fb[1]) != NULL) {
                commander_open_mode(COMMANDER_MODE_A2600);
            }
            emu_running = true;
            break;
        case 9: // Sega SG-1000 (cartridge from the pendrive)
            emu_kind = EMU_KIND_SG1000;
            commander_close();
            if (sg1000_start(tvc_overlay_fb[0], tvc_overlay_fb[1]) != NULL) {
                commander_open_mode(COMMANDER_MODE_SG1000);
            }
            emu_running = true;
            break;
        case 8: // ZX Spectrum 128K (ROMs and AY sound built in)
            emu_kind = EMU_KIND_SPECTRUM;
            restart_spectrum_model(SPECTRUM_128K);
            commander_close();
            emu_running = true;
            break;
        case 7: { // HT-1080Z (ROMs from the pendrive, see ht1080z/ht1080z.h)
            emu_kind = EMU_KIND_HT1080Z;
            const char *err = ht1080z_start(tvc_overlay_fb[0], tvc_overlay_fb[1]);
            commander_close();
            if (err) {
                commander_open_mode(COMMANDER_MODE_HT1080Z);
                commander_set_status(err);
            }
            emu_running = true;
            break;
        }
        case 0x20: // VT-DOS and UPM: the TVC runs them, the card is the disk drive
        case 0x21:
            emu_kind = EMU_KIND_DISK;
            disk_mode_ready = false;
            fill_silence(audio_buffers[0]);
            fill_silence(audio_buffers[1]);
            memset(tvc_overlay_fb, 0, sizeof(tvc_overlay_fb));
            commander_open_mode(cmd == 0x21 ? COMMANDER_MODE_UPM : COMMANDER_MODE_VTDOS);
            emu_running = true;
            break;
        case 5: // Nintendo Game Boy (ROM from the pendrive, see gameboy.h)
            emu_kind = EMU_KIND_GAMEBOY;
            fill_silence(audio_buffers[0]);
            fill_silence(audio_buffers[1]);
            gameboy_draw_border(tvc_overlay_fb[0]);
            gameboy_draw_border(tvc_overlay_fb[1]);
            if (gameboy_resume() != NULL) {
                commander_open_mode(COMMANDER_MODE_GAMEBOY);
            } else {
                commander_close();
            }
            emu_running = true;
            break;
        default:
            // (EMU_CMD_BOOT_SLOT_BASE + n: done by Core 1, see core1_video_entry)
            break;
    }
}

// The TVC runs VT-DOS or UPM and the Commander is not open over it
static inline bool disk_mode_idle(void) {
    return disk_mode_active && !hbf.pause;
}

static bool reset_pressed_latched = false;

// Called while the pendrive works too (usb_host.c): a RESET must not be missed
void disk_mode_service(void) {
    if (!disk_mode_active) return;
    if (gpio_get(PIN_RESET) == 0) hbf_reset();
    hbf_poll();
}

static void check_tvc_reset(void) {
    if (gpio_get(PIN_RESET) == 0) {
        if (!reset_pressed_latched) {
            reset_pressed_latched = true;
            // TVC RESET: stop emulation, turn off overlay, return to TVC BASIC.
            // The card itself must NOT reboot here: the TVC reads the card's
            // I/O ROM right after reset, so a rebooting RP2350 (the former
            // "double reset -> watchdog_reboot") left the TVC without the
            // card (no EXT menu) or crashed it.
            // The overlay PIO belongs to Core 1: video_mode = 0 makes it
            // switch the overlay off (EXTC = 1) at the end of the frame.
            if (disk_mode_active) hbf_reset();      // (its ROM and disks stay)
            else disk_mode_ready = false;
            video_mode = 0;
            emu_running = false;
            pending_emu_cmd = EMU_CMD_NONE;
            commander_close();
            stop_audio();
            spectrum_reset(&spectrum);
            memset((void *)tvc_kbd_matrix, 0, sizeof(tvc_kbd_matrix));
            cartsave_flush();
        }
    } else {
        reset_pressed_latched = false;
    }
}

int main(void) {
    // 0. Another firmware image selected from the TVC menu? Jump into it
    //    before touching any hardware (see fw_select.h).
    fw_select_boot_check();
    for (uint8_t slot = 0; slot < FW_SLOT_COUNT; slot++) {
        if (fw_select_slot_valid(slot)) fw_slots_valid |= (uint8_t)(1u << slot);
    }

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
    gpio_pull_up(PIN_RESET);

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
    const uint8_t *volatile boot_rom = tvc_boot_rom;    // in flash; no second copy in .rodata
    memcpy(tvc_rom_space, boot_rom, sizeof(tvc_boot_rom));
    memset((void *)tvc_kbd_matrix, 0, sizeof(tvc_kbd_matrix));

    // 4. Bus Interrupt Handler is registered on Core 1 (core1_video_entry)

    // 5. Initialize Precomputed Tables & Framebuffers
    init_tables();
    memset(tvc_overlay_fb, 0x00, sizeof(tvc_overlay_fb));

    // 6. Initialize Overlay PIO
    pio_set_gpio_base(pio0, 16);
    gfx_offset = pio_add_program(pio0, &draw_overlay_new_program);
    draw_overlay_new_program_init(pio0, 0, gfx_offset, PIN_6M25, PIN_EC3);
    pio_sm_set_pins64(pio0, 0, 1ull << PIN_EXTC); // EXTC = 1 (transparent)
    pio_sm_set_enabled(pio0, 0, false); // Disabled until TVC sets video_mode != 0

    // 7. Initialize DMA Channel 0 for Scanline Output
    dma_channel_config dma_cfg = dma_channel_get_default_config(0);
    channel_config_set_read_increment(&dma_cfg, true);
    channel_config_set_write_increment(&dma_cfg, false);
    channel_config_set_dreq(&dma_cfg, pio_get_dreq(pio0, 0, true));
    channel_config_set_transfer_data_size(&dma_cfg, DMA_SIZE_32);
    channel_config_set_high_priority(&dma_cfg, true);   // the overlay must never wait
    dma_channel_configure(0, &dma_cfg, &pio0->txf[0], NULL, 64, false);

    // Initialize Audio Subsystem (GPIO 46/47, PWM, DMA Channel 2)
    init_sound_hardware();

    // Initialize Commander data structures
    commander_init();

    // 8. Initialize Spectrum Emulator with back-buffer
    spectrum_init(&spectrum, tvc_overlay_fb[fb_render_idx]);
    spectrum.audio_render_buf = audio_buffers[audio_render_buf_idx];
    emu_running = false;

    // 9. Launch Video Engine on Core 1
    multicore_launch_core1(core1_video_entry);

    core0_stage = STAGE_WAIT_RESET;
    // Wait for TVC power-on reset line to be released (HIGH) and settle
    while (gpio_get(PIN_RESET) == 0) {
        tight_loop_contents();
    }
    sleep_ms(20);

    // USB host is started once, here on Core 0 (its SOF timer and all USB
    // traffic stay on this core, away from the TVC bus IRQ on Core 1).
    core0_stage = STAGE_USB_INIT;
    init_usb_host();

    // 8 MB PSRAM (Game Boy ROMs). Core 1 serves the TVC bus meanwhile; it runs
    // from RAM, so the QMI direct-mode setup of the PSRAM does not disturb it.
    core0_stage = STAGE_PSRAM;
    gameboy_init_hw();

    // 10. Core 0 Main Loop: Spectrum Emulation Engine
    while (1) {
        core0_heartbeat++;
        core0_stage = STAGE_COMMAND;
        check_tvc_reset();
        disk_mode_poll();
        if (disk_mode_active && hbf.pause && !emu_running) {
            // LOCK + ESC: the TVC waits, the Commander changes the disks
            emu_kind = EMU_KIND_DISK;
            fill_silence(audio_buffers[0]);
            fill_silence(audio_buffers[1]);
            memset(tvc_overlay_fb, 0, sizeof(tvc_overlay_fb));
            commander_open_mode(commander_mode());
            emu_running = true;
            video_mode = 3;
        }
        if (disk_mode_idle()) {
            hbf.keys = tvc_kbd_matrix;
            // The TVC works on its own; the card reads the sectors for it.
            // The disks are in PSRAM: the pendrive is only needed for writing.
            if (emu_running) {
                emu_running = false;
                video_mode = 0;
                commander_close();
                stop_audio();
            }
            hbf_poll();
            static uint32_t usb_time;
            if (time_us_32() - usb_time > 1000) {
                usb_time = time_us_32();
                usb_host_poll();
            }
            continue;
        }
        process_emu_command();
        core0_stage = STAGE_USB;
        cartsave_poll();

        if (emu_running) {
            // Wait for 50 Hz VSYNC trigger from Core 1 while continuously polling USB Host
            while (!core0_vsync_trigger && emu_running && !disk_mode_idle()) {
                core0_heartbeat++;
                core0_stage = STAGE_USB;
                usb_host_poll();
                core0_stage = STAGE_COMMAND;
                check_tvc_reset();
                process_emu_command();
                tight_loop_contents();
            }
            core0_vsync_trigger = false;

            if (!emu_running || disk_mode_idle()) continue;

            core0_stage = STAGE_AUDIO;
            // Queue the audio rendered during the previous frame (continuous playback)
            audio_ring_push(audio_buffers[audio_play_buf_idx]);

            // Swap audio buffers
            uint8_t cur_audio_render = audio_render_buf_idx;
            audio_render_buf_idx = audio_play_buf_idx;
            audio_play_buf_idx = cur_audio_render;

            // Point emulator audio rendering to current back-buffer
            spectrum.audio_render_buf = audio_buffers[audio_render_buf_idx];

            if (emu_kind == EMU_KIND_GAMEBOY) {
                core0_stage = STAGE_USB;
                usb_host_poll();
                uint8_t *fb = tvc_overlay_fb[fb_render_idx];
                bool was_commander = commander_is_active();
                if (was_commander) {
                    fill_silence(audio_buffers[audio_render_buf_idx]);
                    core0_stage = STAGE_COMMANDER;
                    commander_update(&spectrum, (const uint8_t *)tvc_kbd_matrix);
                    core0_stage = STAGE_RENDER;
                    if (commander_is_active()) {
                        commander_render(fb);
                    } else {
                        // Commander closed: clear its leftovers in both buffers
                        gameboy_draw_border(tvc_overlay_fb[0]);
                        gameboy_draw_border(tvc_overlay_fb[1]);
                    }
                } else {
                    core0_stage = STAGE_EMULATOR;
                    gameboy_run_tvc_frame(fb, audio_buffers[audio_render_buf_idx],
                                          (const uint8_t *)tvc_kbd_matrix);
                }

                uint8_t cur = fb_render_idx;
                fb_render_idx = fb_display_idx;
                fb_display_idx = cur;
                spectrum.framebuffer = tvc_overlay_fb[fb_render_idx];
                continue;
            }

            // Service USB Host tasks
            core0_stage = STAGE_USB;
            usb_host_poll();
            core0_stage = STAGE_EMULATOR;

            if (commander_is_active()) {
                // USB Commander active: update UI and render over display
                fill_silence(audio_buffers[audio_render_buf_idx]);
                core0_stage = STAGE_COMMANDER;
                commander_update(&spectrum, (const uint8_t *)tvc_kbd_matrix);
                core0_stage = STAGE_RENDER;
                if (commander_is_active()) {
                    commander_render(tvc_overlay_fb[fb_render_idx]);
                } else if (emu_kind == EMU_KIND_PRIMO || emu_kind == EMU_KIND_HT1080Z ||
                           emu_kind == EMU_KIND_SG1000 || emu_kind == EMU_KIND_COLECO ||
                           emu_kind == EMU_KIND_MSX || emu_kind == EMU_KIND_SMS ||
                           emu_kind == EMU_KIND_JUPACE || emu_kind == EMU_KIND_CPC ||
                           emu_kind == EMU_KIND_NES || emu_kind == EMU_KIND_A2600 ||
                           emu_kind == EMU_KIND_ZX81 || emu_kind == EMU_KIND_DISK) {
                    // Commander closed: clear its leftovers in the border
                    memset(tvc_overlay_fb[0], 0, sizeof(tvc_overlay_fb[0]));
                    memset(tvc_overlay_fb[1], 0, sizeof(tvc_overlay_fb[1]));
                }
            } else if (emu_kind == EMU_KIND_DISK) {
                // Only the Commander has a picture; when the disk is ready, the
                // TVC switches over (its bridge program reads REG_DISK_MODE)
                if (disk_mode_active) {
                    video_mode = 0;             // opened by LOCK + ESC: the TVC goes on
                    hbf.pause = false;
                } else if (!disk_mode_ready) commander_open_mode(commander_mode());
            } else if (emu_kind == EMU_KIND_PRIMO) {
                primo_run_tvc_frame(tvc_overlay_fb[fb_render_idx],
                                    audio_buffers[audio_render_buf_idx],
                                    (const uint8_t *)tvc_kbd_matrix);
            } else if (emu_kind == EMU_KIND_NES) {
                nes_run_tvc_frame(tvc_overlay_fb[fb_render_idx],
                                  audio_buffers[audio_render_buf_idx],
                                  (const uint8_t *)tvc_kbd_matrix);
            } else if (emu_kind == EMU_KIND_A2600) {
                a2600_run_tvc_frame(tvc_overlay_fb[fb_render_idx],
                                    audio_buffers[audio_render_buf_idx],
                                    (const uint8_t *)tvc_kbd_matrix);
            } else if (emu_kind == EMU_KIND_ZX81) {
                zx81_run_tvc_frame(tvc_overlay_fb[fb_render_idx],
                                   audio_buffers[audio_render_buf_idx],
                                   (const uint8_t *)tvc_kbd_matrix);
            } else if (emu_kind == EMU_KIND_CPC) {
                cpc_run_tvc_frame(tvc_overlay_fb[fb_render_idx],
                                  audio_buffers[audio_render_buf_idx],
                                  (const uint8_t *)tvc_kbd_matrix);
            } else if (emu_kind == EMU_KIND_JUPACE) {
                jupace_run_tvc_frame(tvc_overlay_fb[fb_render_idx],
                                     audio_buffers[audio_render_buf_idx],
                                     (const uint8_t *)tvc_kbd_matrix);
            } else if (emu_kind == EMU_KIND_SMS) {
                sms_run_tvc_frame(tvc_overlay_fb[fb_render_idx],
                                  audio_buffers[audio_render_buf_idx],
                                  (const uint8_t *)tvc_kbd_matrix);
            } else if (emu_kind == EMU_KIND_MSX) {
                msx_run_tvc_frame(tvc_overlay_fb[fb_render_idx],
                                  audio_buffers[audio_render_buf_idx],
                                  (const uint8_t *)tvc_kbd_matrix);
            } else if (emu_kind == EMU_KIND_COLECO) {
                coleco_run_tvc_frame(tvc_overlay_fb[fb_render_idx],
                                     audio_buffers[audio_render_buf_idx],
                                     (const uint8_t *)tvc_kbd_matrix);
            } else if (emu_kind == EMU_KIND_SG1000) {
                sg1000_run_tvc_frame(tvc_overlay_fb[fb_render_idx],
                                     audio_buffers[audio_render_buf_idx],
                                     (const uint8_t *)tvc_kbd_matrix);
            } else if (emu_kind == EMU_KIND_HT1080Z) {
                ht1080z_run_tvc_frame(tvc_overlay_fb[fb_render_idx],
                                      audio_buffers[audio_render_buf_idx],
                                      (const uint8_t *)tvc_kbd_matrix);
            } else {
                // Normal game running
                spectrum_update_tvc_keyboard(&spectrum, (const uint8_t *)tvc_kbd_matrix);
                spectrum_step_frame(&spectrum);
            }

            // Double buffer flip: atomic swap of front and back buffers
            uint8_t cur_render = fb_render_idx;
            fb_render_idx = fb_display_idx;
            fb_display_idx = cur_render;
            spectrum.framebuffer = tvc_overlay_fb[fb_render_idx];
        } else {
            // Idle loop while TVC is in native mode / boot menu.
            // The TVC bus is served by Core 1, so USB can be polled freely
            // here (keeps the pendrive enumerated and mounted).
            core0_stage = STAGE_IDLE;
            usb_host_poll();
        }
    }

    return 0;
}
