// The NES side of the processor: I/O addresses, sprite DMA, interrupts, frame loop

#include "nes_int.h"
#include "cartsave.h"

#define N (*nes)

// The interrupt lines are looked at before the last cycle of an instruction:
// they must have been there for this long (dots) to be served after it
#define NMI_LEAD 2
#define IRQ_LEAD 3

static uint8_t __attribute__((noinline)) io_read(uint16_t a) {
    if (a < 0x4000) {
        nes_events();
        return N.bus = nes_ppu_read(a);
    }
    if (a >= 0x6000) return N.wram ? (N.bus = N.wram[a & 0x1FFF]) : N.bus;
    if (a == 0x4015) {
        nes_events();
        return nes_apu_read_status();   // (does not drive the external bus)
    }
    if (a == 0x4016 || a == 0x4017) {
        int p = a & 1;
        if (N.strobe) N.shift[p] = N.pad[p];
        uint8_t r = (uint8_t)((N.bus & 0xE0) | (N.shift[p] & 1));
        N.shift[p] = (uint8_t)((N.shift[p] >> 1) | 0x80);
        return N.bus = r;
    }
    return N.bus;
}

static void oam_dma(uint8_t page) {
    N.cyc += 1 + (N.cyc & 1);
    uint16_t a = (uint16_t)(page << 8);
    if (page < 0x20 || page >= 0x60) {
        const uint8_t *src = page < 0x20 ? &N.ram[a & 0x7FF]
                           : page >= 0x80 ? &N.prg[(a >> 13) & 3][a & 0x1FFF]
                           : N.wram ? &N.wram[a & 0x1FFF] : NULL;
        nes_events();
        for (int i = 0; i < 256; i++) {
            uint8_t v = src ? src[i] : N.bus;
            uint8_t o = N.oam_addr++;
            N.oam[o] = ((o & 3) == 2) ? (v & 0xE3) : v;
        }
        N.cyc += 512;
    } else {
        for (int i = 0; i < 256; i++) {
            uint8_t v = m6502_read((uint16_t)(a + i));
            N.cyc++;
            nes_ppu_write(0x2004, v);
        }
    }
}

static void __attribute__((noinline)) io_write(uint16_t a, uint8_t v) {
    if (a < 0x4000) {
        nes_events();
        nes_ppu_write(a, v);
    } else if (a >= 0x8000) {
        nes_events();
        nes_mapper_write(a, v);
        nes_schedule();
    } else if (a >= 0x6000) {
        if (N.wram && N.wram_writable) {
            N.wram[a & 0x1FFF] = v;
            cartsave_nes.touched = true;
        }
        nes_mapper_write_low(a, v);
    } else if (a == 0x4014) {
        oam_dma(v);
    } else if (a == 0x4016) {
        N.strobe = v & 1;
        if (N.strobe) { N.shift[0] = N.pad[0]; N.shift[1] = N.pad[1]; }
    } else if (a < 0x4018) {
        nes_events();
        nes_apu_write(a, v);
        nes_schedule();
    }
}

void nes_schedule(void) {
    // the PPU counts in dots, 3 per cycle
    int32_t d = (int32_t)(N.ppu_event_dot - N.cyc * 3u);
    uint32_t t = N.cyc + (uint32_t)(d > 0 ? (d + 2) / 3 : 0);
    if ((int32_t)(N.apu_event - t) < 0) t = N.apu_event;
    N.next_event = t;
}

void nes_events(void) {
    while ((int32_t)(N.cyc - N.next_event) >= 0) {
        if ((int32_t)(N.cyc - N.apu_event) >= 0) nes_apu_run();
        if ((int32_t)(N.cyc * 3u - N.ppu_event_dot) >= 0) nes_ppu_run();
        nes_schedule();
    }
}

void nes_cpu_reset(void) {
    N.rom_from = 0x8000;
    N.ram_to = 0x2000;
    N.io_read = io_read;
    N.io_write = io_write;
    N.s = (uint8_t)(N.s - 3);
    N.i = N.i_poll = 1;
    N.z = 1;
    N.jammed = false;
    N.nmi_pending = N.nmi_delay = false;
    uint16_t l = N.prg[3][0x1FFC];
    N.pc = (uint16_t)(l | N.prg[3][0x1FFD] << 8);
    N.cyc += 7;
}

void nes_cpu_run_frame(void) {
    N.frame_done = false;
    while (!N.frame_done) {
        if ((int32_t)(N.cyc - N.next_event) >= 0) {
            nes_events();
            continue;
        }
        if (N.jammed) { N.cyc = N.next_event; continue; }
        if (N.nmi_delay) {
            N.nmi_delay = false;            // NMI switched on in the vertical blank: one instruction later
            N.nmi_pending = true;
            N.nmi_dot = N.cyc * 3u;
        } else if (N.nmi_pending && (int32_t)(N.cyc * 3u - N.nmi_dot) >= NMI_LEAD) {
            N.nmi_pending = false;
            N.cyc += 2;
            m6502_interrupt(0xFFFA, 0);
            continue;
        } else if (N.irq && !N.i_poll && (int32_t)(N.cyc * 3u - N.irq_dot) >= IRQ_LEAD) {
            N.cyc += 2;
            m6502_interrupt(0xFFFE, 0);
            continue;
        }
        m6502_step();
    }
}
