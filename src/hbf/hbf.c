#include "hbf.h"
#include <string.h>

// WD1793 status bits
#define ST_BUSY        0x01
#define ST_INDEX       0x02     // type I
#define ST_TRACK0      0x04     // type I
#define ST_NOT_FOUND   0x10     // type I: seek error
#define ST_HEAD_LOADED 0x20     // type I
#define ST_PROTECTED   0x40
#define ST_NOT_READY   0x80

#define DRIVE_TRACKS   80

hbf_t hbf;

static void map_window(void) {
    if (hbf.bank && hbf.module) {
        hbf.low = hbf.module + (hbf.bank == 2 ? 0x2000 : 0);
        hbf.high = hbf.low + 0x1000;
    } else {
        hbf.low = hbf.rom + hbf.rom_page;
        hbf.high = hbf.ram;
    }
}

void hbf_init(uint8_t *rom, uint8_t *ram, const uint8_t *module) {
    memset(&hbf, 0, sizeof(hbf));
    hbf.rom = rom;
    hbf.ram = ram;
    hbf.module = module;
    hbf.type1 = true;
    map_window();
}

void hbf_reset(void) {
    hbf.rom_page = 0;
    hbf.bank = 0;
    map_window();
    hbf.param = 0;
    hbf.drq = hbf.intrq = false;
    hbf.status = 0;
    hbf.type1 = true;
    hbf.wanted = false;
}

const char *hbf_insert(int drive, const uint8_t *image, size_t size) {
    if (drive < 0 || drive >= HBF_DRIVES || !image) return "Nincs ilyen meghajtó";
    hbf_drive_t *d = &hbf.drive[drive];
    d->image = NULL;
    if (size == 0 || size % 512 || size > HBF_IMAGE_MAX) return "Nem TVC lemezkép";
    unsigned total = (unsigned)(size / 512), spt = 9, heads = 2;

    // VT-DOS disks have the geometry in the first sector, like MS-DOS ones
    unsigned bps = image[11] | image[12] << 8, b_total = image[19] | image[20] << 8;
    unsigned b_spt = image[24] | image[25] << 8, b_heads = image[26] | image[27] << 8;
    if (bps == 512 && b_total && b_total <= total && b_spt >= 8 && b_spt <= 10 && (b_heads == 1 || b_heads == 2)) {
        spt = b_spt;
        heads = b_heads;
        total = b_total;
    } else if (total == 80 * 9 || total == 40 * 9) {
        heads = 1;                          // UPM, single sided
    } else if (total % 9) {
        spt = (total % 8) ? 10 : 8;
    }
    if (total % (spt * heads)) return "Nem TVC lemezkép";
    unsigned cyl = total / (spt * heads);
    if (cyl > DRIVE_TRACKS + 4 || cyl < 20) return "Nem TVC lemezkép";
    d->cylinders = (uint8_t)cyl;
    d->heads = (uint8_t)heads;
    d->sectors = (uint8_t)spt;
    d->image = image;
    return NULL;
}

static hbf_drive_t *selected(void) {
    for (int i = 0; i < HBF_DRIVES; i++) {
        if (hbf.param & (1u << i)) return &hbf.drive[i];
    }
    return NULL;
}

// Cylinder of the image under the head: 40 track disks need double steps
static unsigned cylinder(const hbf_drive_t *d) {
    return d->cylinders <= 42 ? d->head_pos / 2u : d->head_pos;
}

static void finish(uint8_t status) {
    hbf.drq = false;
    hbf.status = status;
    hbf.intrq = true;
}

static void want_sector(void) {
    hbf.drq = false;
    hbf.wanted = false;
    hbf.request = hbf.request + 1;          // (never the number of an older one)
    hbf.wanted = true;
}

// Has Core 0 brought the sector?
static void take_sector(void) {
    if (!hbf.wanted || hbf.served != hbf.request) return;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    hbf.wanted = false;
    if (!hbf.found) {
        finish(ST_NOT_FOUND);
        return;
    }
    bool address = (hbf.command & 0xF0) == 0xC0;
    if (address) hbf.sector = hbf.buffer[0];
    hbf.pos = 0;
    hbf.len = address ? 6 : 512;
    hbf.drq = true;
}

// The head moves at once; the software only waits for BUSY to go away
static void type1_command(uint8_t cmd) {
    static int8_t direction = 1;
    hbf_drive_t *d = selected();
    int pos = d ? d->head_pos : 0;
    hbf.type1 = true;
    if (cmd < 0x10) {                       // restore
        pos = 0;
        hbf.track = 0;
    } else if (cmd < 0x20) {                // seek
        pos += hbf.data - hbf.track;
        hbf.track = hbf.data;
    } else {
        if (cmd >= 0x60) direction = -1;
        else if (cmd >= 0x40) direction = 1;
        pos += direction;
        if (cmd & 0x10) hbf.track = (uint8_t)(hbf.track + direction);
    }
    if (pos < 0) pos = 0;
    if (pos > DRIVE_TRACKS + 3) pos = DRIVE_TRACKS + 3;
    if (d) d->head_pos = (uint8_t)pos;
    uint8_t st = (cmd & 0x08) ? ST_HEAD_LOADED : 0;
    if ((cmd & 0x04) && (!d || !d->image || cylinder(d) != hbf.track)) st |= ST_NOT_FOUND;
    finish(st);
}

static void command(uint8_t cmd) {
    hbf.command = cmd;
    hbf.intrq = false;
    hbf.drq = false;
    hbf.wanted = false;                     // forget an unfinished one
    if ((cmd & 0xF0) == 0xD0) {             // force interrupt
        if (hbf.status & ST_BUSY) hbf.status &= (uint8_t)~ST_BUSY;
        else { hbf.type1 = true; hbf.status = 0; }
        hbf.intrq = (cmd & 0x08) != 0;
        return;
    }
    if (cmd < 0x80) {
        type1_command(cmd);
        return;
    }
    hbf_drive_t *d = selected();
    hbf.type1 = false;
    if (!d || !d->image) finish(ST_NOT_READY);
    else if ((cmd & 0xE0) == 0xA0 || (cmd & 0xF0) == 0xF0) finish(ST_PROTECTED);
    else if ((cmd & 0xF0) == 0xE0) finish(ST_NOT_FOUND);    // read track: not used by VT-DOS / UPM
    else {
        hbf.status = ST_BUSY;
        want_sector();
    }
}

uint8_t hbf_io_read(uint32_t reg) {
    take_sector();
    switch (reg) {
        case 0: {
            hbf.intrq = false;
            uint8_t st = hbf.status;
            const hbf_drive_t *d = selected();
            if (!d || !d->image) st |= ST_NOT_READY;
            if (hbf.type1) {
                static uint8_t turns;       // the index hole passes by now and then
                if (d && d->image) st |= ST_PROTECTED | ((++turns & 0x1F) ? 0 : ST_INDEX);
                if (d && d->head_pos == 0) st |= ST_TRACK0;
            } else if (hbf.drq) st |= 0x02;
            return st;
        }
        case 1: return hbf.track;
        case 2: return hbf.sector;
        case 3:
            if (hbf.drq) {
                hbf.data = hbf.buffer[hbf.pos];
                hbf.pos = hbf.pos + 1;
                if (hbf.pos >= hbf.len) {
                    if ((hbf.command & 0xF0) == 0x90) {     // several sectors
                        hbf.sector = hbf.sector + 1;
                        want_sector();
                    } else finish(0);
                }
            }
            return hbf.data;
        case 4: return (uint8_t)((hbf.drq ? 0x80 : 0) | (hbf.intrq ? 0x01 : 0));
        case 9: return hbf.module ? 1 : 0;
        default: return 0;
    }
}

void hbf_io_write(uint32_t reg, uint8_t v) {
    switch (reg) {
        case 0: command(v); break;
        case 1: hbf.track = v; break;
        case 2: hbf.sector = v; break;
        case 3: hbf.data = v; break;
        case 4: hbf.param = v; break;
        case 8: hbf.rom_page = (uint32_t)(v & 0x30u) << 8; map_window(); break;
        case 9:
            if (v == 0xF0) hbf.leave = true;
            else { hbf.bank = v; map_window(); }
            break;
        default: break;
    }
}

void hbf_poll(void) {
    if (!hbf.wanted) return;
    uint32_t req = hbf.request;
    if (req == hbf.served) return;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    static uint8_t turning;                 // the sector that passes by (read address)
    const hbf_drive_t *d = selected();
    uint8_t cmd = hbf.command;
    unsigned side = hbf.param >> 7;
    bool ok = false;
    if (d && d->image && cylinder(d) < d->cylinders && side < d->heads) {
        if ((cmd & 0xF0) == 0xC0) {
            turning = (uint8_t)(turning % d->sectors + 1);
            const uint8_t id[6] = { (uint8_t)cylinder(d), (uint8_t)side, turning, 2, 0, 0 };
            memcpy(hbf.buffer, id, sizeof(id));
            ok = true;
        } else if (cylinder(d) == hbf.track && hbf.sector >= 1 && hbf.sector <= d->sectors &&
                   (!(cmd & 0x02) || ((cmd >> 3) & 1u) == side)) {
            size_t lba = ((size_t)cylinder(d) * d->heads + side) * d->sectors + hbf.sector - 1u;
            memcpy(hbf.buffer, d->image + lba * 512, 512);
            ok = true;
        }
    }
    hbf.found = ok;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    hbf.served = req;           // too late (another command came): Core 1 ignores it
}
