// Atari 2600: address decoding, RIOT, start, the frame loop (see a2600.h)

#include "a2600.h"
#include "a2600_int.h"
#include "commander.h"
#include <string.h>

_Static_assert(sizeof(a2600_t) <= EMU_MACHINE_RAM_SIZE, "Atari 2600 state must fit the machine RAM");

#define T (*a26)
#define TVC_SAMPLES 882
#define SILENCE     (128u << 16)

static bool cart_loaded = false, lock_latched = true;
static uint8_t keys_old = 0xFF;
static uint32_t last_sample = SILENCE;

// --- RIOT -----------------------------------------------------------------------------
static uint8_t porta_lines(void) { return (uint8_t)((T.porta | ~T.ddra) & T.swcha); }

static void porta_changed(void) {
    uint8_t now = porta_lines() & 0x80;
    if (now != T.pa7_old && (now != 0) == T.pa7_rising) T.pa7_flag = 0x40;
    T.pa7_old = now;
}

static uint8_t timer_read(void) {
    uint32_t t = T.cyc - T.timer_start - 1, full = (uint32_t)T.timer_value << T.timer_shift;
    if (t < full || T.timer_value == 0x100) {
        if (T.timer_value != 0x100) return (uint8_t)(T.timer_value - 1 - (t >> T.timer_shift));
    }
    return (uint8_t)(0xFF - (t - full));        // passed zero: one a cycle
}

static bool timer_passed(void) {
    return T.cyc - T.timer_start - 1 >= ((uint32_t)T.timer_value << T.timer_shift);
}

static uint8_t riot_read(uint16_t a) {
    if (!(a & 0x200)) return T.riot_ram[a & 0x7F];
    if (a & 4) {
        if (a & 1) {
            uint8_t r = (uint8_t)((timer_passed() && !T.timer_flag ? 0x80 : 0) | T.pa7_flag);
            T.pa7_flag = 0;
            return r;
        }
        uint8_t r = timer_read();
        // read: the flag is cleared, unless it is just being set
        if (T.cyc - T.timer_start - 1 > (uint32_t)T.timer_value << T.timer_shift) T.timer_flag = 1;
        return r;
    }
    switch (a & 3) {
        case 0: return porta_lines();
        case 1: return T.ddra;
        case 2: return (uint8_t)((T.portb & T.ddrb) | (T.swchb & ~T.ddrb));
        default: return T.ddrb;
    }
}

static void riot_write(uint16_t a, uint8_t v) {
    if (!(a & 0x200)) { T.riot_ram[a & 0x7F] = v; return; }
    if (a & 4) {
        if (a & 0x10) {
            static const uint8_t shifts[4] = { 0, 3, 6, 10 };
            T.timer_shift = shifts[a & 3];
            T.timer_value = v;
            T.timer_start = T.cyc;
            T.timer_flag = 0;
        } else {
            T.pa7_rising = a & 1;
        }
        return;
    }
    switch (a & 3) {
        case 0: T.porta = v; porta_changed(); break;
        case 1: T.ddra = v; porta_changed(); break;
        case 2: T.portb = v; break;
        default: T.ddrb = v; break;
    }
}

// --- address space ----------------------------------------------------------------------
static void wait_for_line(void) {               // WSYNC holds the processor at the next read
    T.cyc--;
    tia_run();
    if (T.wsync) {
        uint32_t left = T.line_start + A26_LINE - T.cyc * 3u;
        T.cyc += (left + 2) / 3;
        T.wsync = false;
    }
    T.cyc++;
}

static uint8_t bus_read(uint16_t a) {
    if (T.wsync) wait_for_line();
    const uint16_t c = a & 0x1FFF;
    if (T.plain_middle && c >= 0x1200 && c < 0x1FE0) return T.bus = T.slice[(c >> 10) & 3][c & 0x3FF];
    if (a & 0x1000) T.bus = cart_read(a);
    else if (a & 0x80) T.bus = riot_read(a);
    else T.bus = tia_read(a);
    cart_fe(a);
    return T.bus;
}

static void bus_write(uint16_t a, uint8_t v) {
    cart_fe(a);
    if (a & 0x1000) { cart_write(a, v); return; }
    if (a & 0x80) riot_write(a, v);
    else tia_write(a, v);
    cart_bus(a);
}

// --- start --------------------------------------------------------------------------------
const char *a2600_load_cart(const uint8_t *file, size_t size) {
    cart_loaded = false;
    if (size == 0 || size > A26_ROM_MAX) return size ? "Túl nagy cartridge" : "Üres fájl";
    emu_machine_ram_claim(EMU_OWNER_A2600);
    memset(a26, 0, sizeof(a2600_t));
    memcpy(T.rom, file, size);
    T.rom_size = (uint32_t)size;
    const char *err = cart_setup();
    if (err) return err;
    cart_loaded = true;
    return a2600_start(NULL, NULL);
}

const char *a2600_start(uint8_t *fb0, uint8_t *fb1) {
    if (!cart_loaded || emu_machine_ram_owner() != EMU_OWNER_A2600) {
        cart_loaded = false;
        return "Válassz cartridge-et (.A26)";
    }
    // everything before the cartridge starts again
    uint8_t type = T.cart_type;
    uint32_t size = T.rom_size;
    uint8_t *ram_wr = T.cart_ram_wr;
    memset(a26, 0, offsetof(a2600_t, cart_ram));
    T.cart_type = type;
    T.rom_size = size;
    T.cart_ram_wr = ram_wr;
    T.bcd = true;
    T.rom_from = 0x10000;
    T.ram_to = 0;
    T.io_read = bus_read;
    T.io_write = bus_write;
    T.swcha = 0xFF;
    T.swchb = 0x0B;                             // colour, both difficulties B
    T.trigger[0] = T.trigger[1] = T.latch[0] = T.latch[1] = 0x80;
    T.paddle[0] = T.paddle[1] = 110;
    for (int i = 0; i < OBJ_COUNT; i++) T.hm[i] = 8;
    T.timer_value = 0x80;
    T.timer_shift = 10;
    T.pa7_old = 0x80;
    cart_reset();
    tia_reset();
    T.i = 1;
    T.s = 0xFD;
    T.pc = m6502_read(0xFFFC);
    T.pc |= (uint16_t)(m6502_read(0xFFFD) << 8);
    if (fb0) memset(fb0, 0, 240 * 128);
    if (fb1) memset(fb1, 0, 240 * 128);
    last_sample = SILENCE;
    lock_latched = true;
    keys_old = 0xFF;
    return NULL;
}

static void run_picture(void) {
    T.frame_done = false;
    // a program without sync signals must not stop the machine
    uint32_t start = T.cyc;
    while (!T.frame_done && T.cyc - start < 76u * 420u) {
        if (T.jammed) T.cyc += 76;
        else m6502_step();
        if (T.jammed || T.cyc * 3u - T.line_start >= 4 * A26_LINE) tia_run();
    }
}

// --- controls -------------------------------------------------------------------------------
static bool paddles = false;

static void controls(const uint8_t *m) {
    uint8_t j[2] = { m[8], m[9] };
    if ((m[5] & 0x40) || (m[6] & 0x04)) j[0] |= 0x08;           // É, X
    uint8_t a = 0xFF;
    for (int p = 0; p < 2; p++) {
        uint8_t up = p ? 0x01 : 0x10;
        T.trigger[p] = 0x80;
        if (paddles) {                          // left - right turns the knob, the button is on "right" / "left"
            int d = (j[p] & 0x40) ? 4 : (j[p] & 0x20) ? -4 : 0;
            T.paddle[p] += d;
            if (T.paddle[p] < 1) T.paddle[p] = 1;
            if (T.paddle[p] > 230) T.paddle[p] = 230;
            if (j[p] & 0x08) a &= (uint8_t)~(p ? 0x40 : 0x80);
            continue;
        }
        if (j[p] & 0x02) a &= (uint8_t)~up;
        if (j[p] & 0x04) a &= (uint8_t)~(up << 1);
        if (j[p] & 0x40) a &= (uint8_t)~(up << 2);
        if (j[p] & 0x20) a &= (uint8_t)~(up << 3);
        if (j[p] & 0x08) T.trigger[p] = 0;
        if (T.trigger[p] == 0) T.latch[p] = 0;
    }
    T.swcha = a;
    porta_changed();

    uint8_t b = T.swchb | 0x03;
    if (m[5] & 0x10) b &= (uint8_t)~0x01;                       // RETURN: RESET
    if ((m[7] & 0x20) || (m[5] & 0x20)) b &= (uint8_t)~0x02;    // SPACE, Ű: SELECT
    uint8_t keys = (uint8_t)(((m[0] & 0x40) ? 1 : 0) | ((m[0] & 0x04) ? 2 : 0) | ((m[0] & 0x02) ? 4 : 0) | ((m[3] & 0x40) ? 8 : 0));
    uint8_t hit = keys & (uint8_t)~keys_old;
    keys_old = keys;
    if (hit & 1) b ^= 0x40;                     // 1, 2: difficulty A / B
    if (hit & 2) b ^= 0x80;
    if (hit & 4) b ^= 0x08;                     // 3: colour / black and white
    if (hit & 8) paddles = !paddles;            // P
    T.swchb = b;
}

void a2600_run_tvc_frame(uint8_t *fb, uint32_t *audio_buf, const uint8_t *m) {
    bool stop = !cart_loaded;
    if (m[6] & 0x20) {                          // LOCK: cartridge selector
        if (!lock_latched) {
            lock_latched = true;
            commander_open_mode(COMMANDER_MODE_A2600);
            stop = true;
        }
    } else {
        lock_latched = false;
    }
    if (stop) {
        if (audio_buf) for (int i = 0; i < TVC_SAMPLES; i++) audio_buf[i] = SILENCE;
        return;
    }

    controls(m);
    // as many pictures as the sound needs, the last one is shown
    int one = T.pal ? 884 : 736, todo = 0;
    for (int have = (int)(T.fifo_wr - T.fifo_rd); todo < 3 && have < TVC_SAMPLES + one; have += one) todo++;
    for (; todo > 0; todo--) {
        T.fb = todo == 1 ? fb : NULL;
        run_picture();
    }

    for (int i = 0; i < TVC_SAMPLES; i++) {
        if (T.fifo_rd != T.fifo_wr) {
            uint16_t v = T.fifo[T.fifo_rd++ & (A26_FIFO_LEN - 1)];
            last_sample = (uint32_t)(v >> 8) << 16 | (v & 0xFF);
        }
        if (audio_buf) audio_buf[i] = last_sample;
    }
}
