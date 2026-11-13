// uPD765A floppy controller (see fdc765.h). Command set and status bits
// after the NEC uPD765 data sheet; .DSK layout after the CPCWiki "Disk image
// file format" page.

#include "fdc765.h"
#include <string.h>

enum { PH_CMD, PH_EXEC, PH_RESULT };

const char *fdc_insert(fdc_t *f, uint8_t *image, size_t size) {
    memset(f, 0, sizeof(*f));
    f->st0_int = 0xFF;
    if (size < 0x200) return "Hibás .DSK fájl";
    bool ext = memcmp(image, "EXTENDED", 8) == 0;
    if (!ext && memcmp(image, "MV - CPC", 8) != 0) return "Nem CPC .DSK fájl";
    int tracks = image[0x30], sides = image[0x31];
    if (sides < 1 || sides > 2 || tracks < 1) return "Hibás .DSK fejléc";
    if (tracks > 84) tracks = 84;
    uint32_t pos = 0x100;
    for (int t = 0; t < tracks; t++) {
        for (int s = 0; s < sides; s++) {
            uint32_t tsize = ext ? (uint32_t)image[0x34 + t * sides + s] << 8
                                 : (uint32_t)(image[0x32] | image[0x33] << 8);
            if (tsize && pos + 0x100 <= size && memcmp(image + pos, "Track-Info", 10) == 0) {
                f->track_off[t][s] = pos;
            }
            pos += tsize;
        }
    }
    f->image = image;
    f->size = size;
    f->extended = ext;
    f->tracks = tracks;
    f->sides = sides;
    return NULL;
}

// Sector info of a track: returns the Track-Info block (NULL: unformatted)
static const uint8_t *track_info(fdc_t *f, int track, int side) {
    if (!f->image || track >= f->tracks || side >= f->sides) return NULL;
    uint32_t o = f->track_off[track][side];
    return o ? f->image + o : NULL;
}

// Sector n of a track: info (8 bytes) and data
static bool sector_at(fdc_t *f, int track, int side, int n, const uint8_t **info, uint8_t **data, int *len) {
    const uint8_t *ti = track_info(f, track, side);
    if (!ti || n >= ti[0x15]) return false;
    uint32_t off = (uint32_t)(ti - f->image) + 0x100;
    for (int i = 0; i <= n; i++) {
        const uint8_t *si = ti + 0x18 + i * 8;
        int l = f->extended ? (si[6] | si[7] << 8) : (128 << (ti[0x14] & 7));
        if (i == n) {
            if (off + (uint32_t)l > f->size) return false;
            *info = si;
            *data = f->image + off;
            *len = l;
            return true;
        }
        off += (uint32_t)l;
    }
    return false;
}

static int find_sector(fdc_t *f, int track, int side, uint8_t r, const uint8_t **info, uint8_t **data, int *len) {
    const uint8_t *ti = track_info(f, track, side);
    if (!ti) return -1;
    for (int i = 0; i < ti[0x15]; i++) {
        if (sector_at(f, track, side, i, info, data, len) && (*info)[2] == r) return i;
    }
    return -1;
}

const uint8_t *fdc_find_sector(fdc_t *f, int track, int side, uint8_t r, int *len) {
    const uint8_t *info;
    uint8_t *data;
    if (find_sector(f, track, side, r, &info, &data, len) < 0) return NULL;
    return data;
}

static int cmd_length(uint8_t c) {
    switch (c & 0x1F) {
        case 0x02: return 9;    // read track
        case 0x03: return 3;    // specify
        case 0x04: return 2;    // sense drive status
        case 0x05: case 0x09: return 9;   // write (deleted) data
        case 0x06: case 0x0C: return 9;   // read (deleted) data
        case 0x07: return 2;    // recalibrate
        case 0x08: return 1;    // sense interrupt status
        case 0x0A: return 2;    // read ID
        case 0x0D: return 6;    // format track
        case 0x0F: return 3;    // seek
        case 0x11: case 0x19: case 0x1D: return 9;  // scan
        default: return 1;
    }
}

static void result(fdc_t *f, const uint8_t *r, int n) {
    memcpy(f->res, r, (size_t)n);
    f->res_len = n;
    f->res_pos = 0;
    f->phase = PH_RESULT;
}

static uint8_t st0_base(fdc_t *f) {
    return (uint8_t)((f->cmd[1] & 3) | (f->head << 2));
}

static bool drive_ready(fdc_t *f) {
    return (f->cmd[1] & 3) == 0 && f->image != NULL;
}

static void rw_result(fdc_t *f, uint8_t st0, uint8_t st1, uint8_t st2) {
    uint8_t r[7] = { st0, st1, st2, f->cmd[2], f->cmd[3], f->cur_r, f->cmd[5] };
    result(f, r, 7);
}

// Start the transfer of sector f->cur_r (read or write)
static void rw_sector(fdc_t *f) {
    const uint8_t *info;
    uint8_t *data;
    int len;
    if (find_sector(f, f->pcn, f->head, f->cur_r, &info, &data, &len) < 0) {
        rw_result(f, (uint8_t)(0x40 | st0_base(f)), 0x04, 0x00);   // no data
        return;
    }
    // the sector's own status bits (e.g. CRC errors used by protections)
    uint8_t st1 = info[4] & 0x25, st2 = info[5] & 0x61;
    if ((f->cmd[0] & 0x1F) == 0x06 && (info[5] & 0x40)) st2 |= 0x40;  // deleted data mark
    int n = f->cmd[5] ? (128 << (f->cmd[5] & 7)) : f->cmd[8];
    if (n > len) n = len;
    (void)st1; (void)st2;
    f->xfer = data;
    f->xfer_len = n;
    f->xfer_pos = 0;
    f->phase = PH_EXEC;
}

static void sector_done(fdc_t *f) {
    if (f->cur_r == f->eot) {
        // end of cylinder: the CPC has no TC line, so commands end like this
        rw_result(f, (uint8_t)(0x40 | st0_base(f)), 0x80, 0x00);
        return;
    }
    f->cur_r++;
    rw_sector(f);
}

static void execute(fdc_t *f) {
    uint8_t c = f->cmd[0] & 0x1F;
    f->head = (f->cmd[1] >> 2) & 1;
    switch (c) {
        case 0x03:                                      // specify
            f->phase = PH_CMD;
            break;
        case 0x04: {                                    // sense drive status
            uint8_t st3 = (uint8_t)(f->cmd[1] & 7);
            if (drive_ready(f)) st3 |= 0x20;
            if (f->pcn == 0) st3 |= 0x10;
            if (f->sides == 2) st3 |= 0x08;
            uint8_t r[1] = { st3 };
            result(f, r, 1);
            break;
        }
        case 0x07:                                      // recalibrate
            if ((f->cmd[1] & 3) == 0) f->pcn = 0;
            f->st0_int = (uint8_t)(((f->cmd[1] & 3) == 0 && f->image ? 0x20 : 0x68) | (f->cmd[1] & 3));
            f->phase = PH_CMD;
            break;
        case 0x0F:                                      // seek
            if ((f->cmd[1] & 3) == 0) f->pcn = f->cmd[2];
            f->st0_int = (uint8_t)(((f->cmd[1] & 3) == 0 && f->image ? 0x20 : 0x68) | (f->cmd[1] & 3));
            f->phase = PH_CMD;
            break;
        case 0x08: {                                    // sense interrupt status
            if (f->st0_int == 0xFF) {
                uint8_t r[1] = { 0x80 };
                result(f, r, 1);
            } else {
                uint8_t r[2] = { f->st0_int, f->pcn };
                f->st0_int = 0xFF;
                result(f, r, 2);
            }
            break;
        }
        case 0x0A: {                                    // read ID
            const uint8_t *ti = drive_ready(f) ? track_info(f, f->pcn, f->head) : NULL;
            if (!ti || ti[0x15] == 0) {
                uint8_t r[7] = { (uint8_t)(0x40 | st0_base(f) | (drive_ready(f) ? 0 : 0x08)), 0x01, 0, 0, 0, 0, 0 };
                result(f, r, 7);
                break;
            }
            const uint8_t *si = ti + 0x18 + (f->idx % ti[0x15]) * 8;
            f->idx++;
            uint8_t r[7] = { st0_base(f), 0, 0, si[0], si[1], si[2], si[3] };
            result(f, r, 7);
            break;
        }
        case 0x06: case 0x0C: case 0x05: case 0x09:     // read / write data
            if (!drive_ready(f)) {
                rw_result(f, (uint8_t)(0x48 | st0_base(f)), 0, 0);
                break;
            }
            f->exec_write = (c == 0x05 || c == 0x09);
            f->cur_r = f->cmd[4];
            f->eot = f->cmd[6];
            rw_sector(f);
            break;
        case 0x0D:                                      // format track: accept, keep the data
            if (!drive_ready(f)) {
                uint8_t r[7] = { (uint8_t)(0x48 | st0_base(f)), 0, 0, 0, 0, 0, 0 };
                result(f, r, 7);
                break;
            }
            f->exec_write = true;
            f->format_count = f->cmd[3] * 4;
            f->xfer = f->format_buf;
            f->xfer_len = f->format_count;
            f->xfer_pos = 0;
            f->phase = f->format_count ? PH_EXEC : PH_RESULT;
            if (!f->format_count) {
                uint8_t r[7] = { st0_base(f), 0, 0, f->pcn, (uint8_t)f->head, 1, f->cmd[2] };
                result(f, r, 7);
            }
            break;
        default: {                                      // invalid / not emulated
            uint8_t r[1] = { 0x80 };
            result(f, r, 1);
            break;
        }
    }
}

uint8_t fdc_read_status(fdc_t *f) {
    switch (f->phase) {
        case PH_CMD:    return 0x80;
        case PH_EXEC:   return (uint8_t)(f->exec_write ? 0xB0 : 0xF0);
        default:        return 0xD0;
    }
}

uint8_t fdc_read_data(fdc_t *f) {
    if (f->phase == PH_EXEC && !f->exec_write) {
        uint8_t v = f->xfer[f->xfer_pos++];
        if (f->xfer_pos >= f->xfer_len) sector_done(f);
        return v;
    }
    if (f->phase == PH_RESULT) {
        uint8_t v = f->res[f->res_pos++];
        if (f->res_pos >= f->res_len) f->phase = PH_CMD;
        return v;
    }
    return 0xFF;
}

void fdc_write_data(fdc_t *f, uint8_t v) {
    if (f->phase == PH_EXEC && f->exec_write) {
        if ((f->cmd[0] & 0x1F) == 0x0D) {               // format: 4 ID bytes per sector
            f->format_buf[f->xfer_pos & 3] = v;
            f->xfer_pos++;
            if ((f->xfer_pos & 3) == 0) {
                // fill the sector's data if it exists (same layout)
                const uint8_t *info;
                uint8_t *data;
                int len;
                if (find_sector(f, f->pcn, f->head, f->format_buf[2], &info, &data, &len) >= 0) {
                    memset(data, f->cmd[5], (size_t)len);
                }
            }
            if (f->xfer_pos >= f->xfer_len) {
                uint8_t r[7] = { st0_base(f), 0, 0, f->pcn, (uint8_t)f->head, 1, f->cmd[2] };
                result(f, r, 7);
            }
            return;
        }
        f->xfer[f->xfer_pos++] = v;
        if (f->xfer_pos >= f->xfer_len) sector_done(f);
        return;
    }
    if (f->phase != PH_CMD) return;
    if (f->cmd_pos == 0) f->cmd_len = cmd_length(v);
    f->cmd[f->cmd_pos++] = v;
    if (f->cmd_pos >= f->cmd_len) {
        f->cmd_pos = 0;
        execute(f);
    }
}
