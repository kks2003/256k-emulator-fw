#include "image_fs.h"
#include <string.h>

// UPM: 80 tracks x 2 x 9 sectors, the first 2 cylinders are not used by the files
#define UPM_SIZE      737280u
#define UPM_DIR       18432u
#define UPM_ENTRIES   128u
#define UPM_BLOCK     2048u
#define UPM_BLOCKS    351u      // the first 2 hold the directory
#define UPM_EXTENT    16384u    // one directory entry: 8 blocks

#define NONE 0xFFFFFFFFu

static uint32_t get16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }

static void put(image_fs_t *fs, uint32_t at, const void *src, size_t n) {
    if (!n || at + n > fs->size) return;
    memcpy(fs->img + at, src, n);
    for (uint32_t s = at / 512; s <= (at + n - 1) / 512; s++) fs->changed(s);
}

static void fill(image_fs_t *fs, uint32_t at, uint8_t v, size_t n) {
    if (!n || at + n > fs->size) return;
    memset(fs->img + at, v, n);
    for (uint32_t s = at / 512; s <= (at + n - 1) / 512; s++) fs->changed(s);
}

// --- FAT12 ---------------------------------------------------------------------

static uint32_t fat_get(const image_fs_t *fs, uint32_t c) {
    uint32_t v = get16(fs->img + fs->fat_at * 512 + c * 3 / 2);
    return (c & 1) ? v >> 4 : v & 0xFFF;
}

static void fat_set(image_fs_t *fs, uint32_t c, uint32_t v) {
    uint32_t at = fs->fat_at * 512 + c * 3 / 2, old = get16(fs->img + at);
    v = (c & 1) ? (old & 0x000F) | v << 4 : (old & 0xF000) | v;
    uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
    for (uint32_t i = 0; i < fs->fats; i++) put(fs, at + i * fs->fat_len * 512, b, 2);
}

static bool good_cluster(const image_fs_t *fs, uint32_t c) {
    return c >= 2 && c < fs->clusters + 2;
}

static uint32_t cluster_at(const image_fs_t *fs, uint32_t c) {
    return (fs->data_at + (c - 2) * fs->per_cluster) * 512;
}

// The n-th cluster of a chain, 0: none
static uint32_t chain(const image_fs_t *fs, uint32_t c, uint32_t n) {
    while (n-- && good_cluster(fs, c)) c = fat_get(fs, c);
    return good_cluster(fs, c) ? c : 0;
}

static uint32_t free_cluster(const image_fs_t *fs) {
    for (uint32_t c = 2; c < fs->clusters + 2; c++) {
        if (fat_get(fs, c) == 0) return c;
    }
    return 0;
}

static void free_chain(image_fs_t *fs, uint32_t c) {
    for (uint32_t i = 0; i < fs->clusters && good_cluster(fs, c); i++) {
        uint32_t next = fat_get(fs, c);
        fat_set(fs, c, 0);
        c = next;
    }
}

static const char *open_fat(image_fs_t *fs) {
    const uint8_t *b = fs->img;
    uint32_t total;
    if (get16(b + 11) == 512 && b[13] && b[13] <= 8 && !(b[13] & (b[13] - 1)) && get16(b + 14) &&
        (b[16] == 1 || b[16] == 2) && get16(b + 17) && get16(b + 22) && get16(b + 22) <= 12) {
        fs->per_cluster = b[13];
        fs->fat_at = get16(b + 14);
        fs->fats = b[16];
        fs->root_entries = get16(b + 17);
        total = get16(b + 19);
        fs->fat_len = get16(b + 22);
    } else {
        // no parameters in the boot sector: the standard ones of the size
        total = fs->size / 512;
        fs->per_cluster = (total == 320 || total == 360) ? 1 : 2;
        fs->fat_at = 1;
        fs->fats = 2;
        fs->root_entries = fs->per_cluster == 1 ? 64 : 112;
        fs->fat_len = total == 1440 ? 3 : (total == 360 || total == 720 || total == 1280) ? 2 : 1;
    }
    if (total > fs->size / 512) total = fs->size / 512;
    fs->root_at = fs->fat_at + fs->fats * fs->fat_len;
    fs->data_at = fs->root_at + (fs->root_entries * 32 + 511) / 512;
    if (fs->data_at >= total) return "Ismeretlen lemezformátum";
    const uint8_t *fat = b + fs->fat_at * 512;
    if (fat[0] < 0xF8 || fat[1] != 0xFF || fat[2] != 0xFF) return "Ismeretlen lemezformátum";
    fs->clusters = (total - fs->data_at) / fs->per_cluster;
    if (fs->clusters > fs->fat_len * 512 * 2 / 3 - 2) fs->clusters = fs->fat_len * 512 * 2 / 3 - 2;
    return NULL;
}

// Place of a directory entry of the folder, NONE after the last
static uint32_t fat_entry_at(const image_fs_t *fs, uint32_t i) {
    if (!fs->folder) return i < fs->root_entries ? fs->root_at * 512 + i * 32 : NONE;
    uint32_t per = fs->per_cluster * 16;
    if (i / per >= fs->clusters) return NONE;
    uint32_t c = chain(fs, fs->folder, i / per);
    return c ? cluster_at(fs, c) + i % per * 32 : NONE;
}

// --- UPM -----------------------------------------------------------------------

static bool upm_used(const uint8_t *e) {
    if (e[0] > 15) return false;
    for (int i = 1; i < 12; i++) {
        if ((e[i] & 0x7F) < 0x20 || (e[i] & 0x7F) == 0x7F) return false;
    }
    return true;
}

static bool upm_same(const uint8_t *a, const uint8_t *b) {
    if (a[0] != b[0]) return false;
    for (int i = 1; i < 12; i++) if ((a[i] ^ b[i]) & 0x7F) return false;
    return true;
}

static bool upm_has_data(const uint8_t *e) {
    for (int i = 16; i < 32; i++) if (e[i]) return true;
    return false;
}

static uint32_t upm_extent(const uint8_t *e) { return (e[14] & 0x3Fu) * 32 + (e[12] & 0x1Fu); }

static uint8_t *upm_entry(const image_fs_t *fs, uint32_t i) { return fs->img + UPM_DIR + i * 32; }

static uint32_t upm_block(const image_fs_t *fs, const image_file_t *f, uint32_t n) {
    for (uint32_t i = 0; i < UPM_ENTRIES; i++) {
        const uint8_t *e = upm_entry(fs, i);
        if (upm_used(e) && upm_same(e, fs->img + f->at) && upm_has_data(e) && upm_extent(e) == n / 8) {
            uint32_t b = get16(e + 16 + n % 8 * 2);
            return b >= 2 && b < UPM_BLOCKS ? b : 0;
        }
    }
    return 0;
}

static uint32_t upm_map(const image_fs_t *fs, uint8_t *used) {     // returns the free blocks
    uint32_t n = 0;
    memset(used, 0, UPM_BLOCKS);
    used[0] = used[1] = 1;
    for (uint32_t i = 0; i < UPM_ENTRIES; i++) {
        const uint8_t *e = upm_entry(fs, i);
        if (e[0] > 31) continue;
        for (int k = 16; k < 32; k += 2) if (get16(e + k) < UPM_BLOCKS) used[get16(e + k)] = 1;
    }
    for (uint32_t i = 0; i < UPM_BLOCKS; i++) if (!used[i]) n++;
    return n;
}

// --- both ----------------------------------------------------------------------

const char *image_fs_open(image_fs_t *fs, uint8_t *img, uint32_t size, void (*changed)(uint32_t lba)) {
    memset(fs, 0, sizeof(*fs));
    fs->img = img;
    fs->size = size;
    fs->changed = changed;
    if (size < 512 * 320) return "Nem TVC lemezkép";
    const char *err = open_fat(fs);
    if (!err) return NULL;
    // UPM: each used or deleted entry of the directory must look like one
    if (size != UPM_SIZE) return err;
    for (uint32_t i = 0; i < UPM_ENTRIES; i++) {
        const uint8_t *e = upm_entry(fs, i);
        if (e[0] != 0xE5 && !upm_used(e)) return err;
    }
    fs->upm = true;
    return NULL;
}

static void make_name(const uint8_t *e, char *name) {       // e: 11 characters
    int n = 0;
    for (int i = 0; i < 11; i++) {
        uint8_t c = e[i] & 0x7F;
        if (c == ' ') continue;
        if (i >= 8 && n && !memchr(name, '.', (size_t)n)) name[n++] = '.';
        name[n++] = (c < 0x21 || c > 0x7E) ? '_' : (char)c;
    }
    name[n] = '\0';
}

bool image_fs_get(image_fs_t *fs, uint32_t at, image_file_t *f) {
    const uint8_t *e = fs->img + at;
    memset(f, 0, sizeof(*f));
    f->at = at;
    if (fs->upm) {
        make_name(e + 1, f->name);
        for (uint32_t i = 0; i < UPM_ENTRIES; i++) {
            const uint8_t *x = upm_entry(fs, i);
            if (!upm_used(x) || !upm_same(x, e) || !upm_has_data(x)) continue;
            uint32_t end = upm_extent(x) * UPM_EXTENT + (x[15] > 128 ? 128u : x[15]) * 128u;
            if (end > f->size) f->size = end;
        }
        return true;
    }
    make_name(e, f->name);
    f->dir = (e[11] & 0x10) != 0;
    f->start = get16(e + 26);
    f->size = get16(e + 28) | get16(e + 30) << 16;
    return true;
}

bool image_fs_next(image_fs_t *fs, uint32_t *pos, image_file_t *f) {
    for (;;) {
        uint32_t i = (*pos)++;
        if (fs->upm) {
            if (i >= UPM_ENTRIES) return false;
            const uint8_t *e = upm_entry(fs, i);
            if (!upm_used(e)) continue;
            bool first = true;
            for (uint32_t k = 0; k < i && first; k++) {
                first = !(upm_used(upm_entry(fs, k)) && upm_same(upm_entry(fs, k), e));
            }
            if (first) return image_fs_get(fs, UPM_DIR + i * 32, f);
            continue;
        }
        uint32_t at = fat_entry_at(fs, i);
        if (at == NONE || fs->img[at] == 0) return false;
        const uint8_t *e = fs->img + at;
        if (e[0] == 0xE5 || (e[11] & 0x08)) continue;       // deleted, volume name
        if (e[0] == '.') continue;                          // "." and ".."
        return image_fs_get(fs, at, f);
    }
}

uint32_t image_fs_free(image_fs_t *fs) {
    if (fs->upm) {
        uint8_t used[UPM_BLOCKS];
        return upm_map(fs, used) * UPM_BLOCK;
    }
    uint32_t n = 0;
    for (uint32_t c = 2; c < fs->clusters + 2; c++) if (fat_get(fs, c) == 0) n++;
    return n * fs->per_cluster * 512;
}

// Where byte `pos` of the file is; *room: bytes up to the end of its block
static uint32_t data_at(const image_fs_t *fs, const image_file_t *f, uint32_t pos, uint32_t *room) {
    uint32_t block = fs->upm ? UPM_BLOCK : fs->per_cluster * 512, at;
    if (fs->upm) {
        uint32_t b = upm_block(fs, f, pos / block);
        if (!b) return NONE;
        at = UPM_DIR + b * block;
    } else {
        if (pos / block >= fs->clusters) return NONE;
        uint32_t c = chain(fs, f->start, pos / block);
        if (!c) return NONE;
        at = cluster_at(fs, c);
    }
    *room = block - pos % block;
    return at + pos % block;
}

size_t image_fs_read(image_fs_t *fs, const image_file_t *f, uint32_t pos, uint8_t *dst, size_t n) {
    size_t done = 0;
    while (done < n && pos < f->size) {
        uint32_t room, at = data_at(fs, f, pos, &room);
        if (at == NONE) break;
        if (room > n - done) room = (uint32_t)(n - done);
        if (room > f->size - pos) room = f->size - pos;
        memcpy(dst + done, fs->img + at, room);
        done += room;
        pos += room;
    }
    return done;
}

size_t image_fs_write(image_fs_t *fs, const image_file_t *f, uint32_t pos, const uint8_t *src, size_t n) {
    size_t done = 0;
    while (done < n) {
        uint32_t room, at = data_at(fs, f, pos, &room);
        if (at == NONE) break;
        if (room > n - done) room = (uint32_t)(n - done);
        put(fs, at, src + done, room);
        done += room;
        pos += room;
    }
    return done;
}

// Long name -> 11 characters; false: it had to be changed
static bool short_name(const char *name, uint8_t *out) {
    static const char fold[][3] = {
        "\xC3\x81", "\xC3\xA1", "\xC3\x89", "\xC3\xA9", "\xC3\x8D", "\xC3\xAD", "\xC3\x93", "\xC3\xB3",
        "\xC3\x96", "\xC3\xB6", "\xC5\x90", "\xC5\x91", "\xC3\x9A", "\xC3\xBA", "\xC3\x9C", "\xC3\xBC",
        "\xC5\xB0", "\xC5\xB1",
    };
    static const char base[] = "AEIOOOUUU";
    memset(out, ' ', 11);
    const char *dot = strrchr(name, '.');
    if (dot == name) dot = NULL;
    int n = 0, end = 8;
    bool same = true;
    for (const char *p = name; *p; p++) {
        if (p == dot) {
            n = 8;
            end = 11;
            continue;
        }
        uint8_t c = (uint8_t)*p;
        if ((c & 0xC0) == 0x80) continue;               // (the rest of a letter)
        if (c >= 'a' && c <= 'z') c -= 32;
        else if (c >= 0x80) {
            uint8_t to = '_';
            for (size_t i = 0; i < sizeof(fold) / sizeof(fold[0]); i++) {
                if (memcmp(p, fold[i], 2) == 0) to = (uint8_t)base[i / 2];
            }
            c = to;
            same = false;
        } else if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("_-!#$%&()@", c))) {
            same = false;
            if (c == ' ') continue;
            c = '_';
        }
        if (n < end) out[n++] = c;
        else same = false;
    }
    if (out[0] == ' ') {
        out[0] = '_';
        same = false;
    }
    return same;
}

static bool name_taken(image_fs_t *fs, const uint8_t *raw) {
    for (uint32_t i = 0; ; i++) {
        uint32_t at = fs->upm ? (i < UPM_ENTRIES ? UPM_DIR + i * 32 : NONE) : fat_entry_at(fs, i);
        if (at == NONE) return false;
        const uint8_t *e = fs->img + at;
        if (fs->upm) {
            uint8_t x[12] = { 0 };
            memcpy(x + 1, raw, 11);
            if (upm_same(e, x)) return true;            // (user 0)
        } else {
            if (e[0] == 0) return false;
            if (!(e[11] & 0x08) && memcmp(e, raw, 11) == 0) return true;
        }
    }
}

static const char full[] = "Nem fér rá a lemezre";
static const char dir_full[] = "Betelt a lemez könyvtára";

static const char *create_upm(image_fs_t *fs, const uint8_t *raw, uint32_t size, image_file_t *f) {
    uint8_t used[UPM_BLOCKS];
    uint32_t blocks = (size + UPM_BLOCK - 1) / UPM_BLOCK, records = (size + 127) / 128;
    uint32_t extents = size ? (size + UPM_EXTENT - 1) / UPM_EXTENT : 1, slots = 0;
    if (blocks > upm_map(fs, used)) return full;
    for (uint32_t i = 0; i < UPM_ENTRIES; i++) if (upm_entry(fs, i)[0] == 0xE5) slots++;
    if (extents > slots) return dir_full;
    uint32_t slot = 0, block = 0;
    for (uint32_t x = 0; x < extents; x++) {
        while (upm_entry(fs, slot)[0] != 0xE5) slot++;
        uint8_t e[32] = { 0 };
        memcpy(e + 1, raw, 11);
        e[12] = x & 31;
        e[14] = (uint8_t)(x >> 5);
        uint32_t r = records - x * 128;
        e[15] = (uint8_t)(r > 128 ? 128 : r);
        for (uint32_t k = 0; k < 8 && blocks; k++, blocks--) {
            while (used[block]) block++;
            used[block] = 1;
            e[16 + k * 2] = (uint8_t)block;
            e[17 + k * 2] = (uint8_t)(block >> 8);
        }
        put(fs, UPM_DIR + slot * 32, e, 32);
        if (x == 0) f->at = UPM_DIR + slot * 32;
    }
    image_fs_get(fs, f->at, f);
    if (size % 128) {                                   // CP/M: ^Z up to the end of the record
        uint32_t room, at = data_at(fs, f, size, &room);
        if (at != NONE) fill(fs, at, 0x1A, 128 - size % 128);
    }
    return NULL;
}

static const char *create_fat(image_fs_t *fs, const uint8_t *raw, uint32_t size, uint16_t date, uint16_t time, image_file_t *f) {
    uint32_t bytes = fs->per_cluster * 512, need = (size + bytes - 1) / bytes, room = image_fs_free(fs) / bytes;
    if (need > room) return full;
    // a free place in the folder
    uint32_t i = 0, at;
    while ((at = fat_entry_at(fs, i)) != NONE && fs->img[at] != 0xE5 && fs->img[at] != 0) i++;
    if (at == NONE) {
        if (!fs->folder) return dir_full;
        if (need + 1 > room) return full;
        uint32_t last = fs->folder, c = free_cluster(fs);
        for (uint32_t k = 0; k < fs->clusters && good_cluster(fs, fat_get(fs, last)); k++) last = fat_get(fs, last);
        fat_set(fs, last, c);
        fat_set(fs, c, 0xFFF);
        at = cluster_at(fs, c);
        fill(fs, at, 0, bytes);
    } else if (fs->img[at] == 0) {
        // the entry after it is the new end (VT-DOS formats with zeros, others may not)
        uint32_t next = fat_entry_at(fs, i + 1);
        if (next != NONE && fs->img[next] != 0) fill(fs, next, 0, 1);
    }
    uint32_t first = 0, prev = 0;
    while (need--) {
        uint32_t c = free_cluster(fs);
        fat_set(fs, c, 0xFFF);
        if (prev) fat_set(fs, prev, c);
        else first = c;
        prev = c;
    }
    uint8_t e[32] = { 0 };
    memcpy(e, raw, 11);
    e[11] = 0x20;
    e[22] = (uint8_t)time;
    e[23] = (uint8_t)(time >> 8);
    e[24] = (uint8_t)date;
    e[25] = (uint8_t)(date >> 8);
    e[26] = (uint8_t)first;
    e[27] = (uint8_t)(first >> 8);
    for (int k = 0; k < 4; k++) e[28 + k] = (uint8_t)(size >> (8 * k));
    put(fs, at, e, 32);
    image_fs_get(fs, at, f);
    return NULL;
}

const char *image_fs_create(image_fs_t *fs, const char *name, uint32_t size, uint16_t date, uint16_t time, image_file_t *f) {
    uint8_t raw[11];
    bool same = short_name(name, raw);
    if (name_taken(fs, raw)) {
        if (same) return "Már van ilyen nevű fájl";
        // a name that was cut: the last character becomes a number
        int n = 8;
        while (n > 1 && raw[n - 1] == ' ') n--;
        if (n < 8) n++;
        char d = '1';
        for (; d <= '9'; d++) {
            raw[n - 1] = (uint8_t)d;
            if (!name_taken(fs, raw)) break;
        }
        if (d > '9') return "Már van ilyen nevű fájl";
    }
    if (size > fs->size) return full;
    return fs->upm ? create_upm(fs, raw, size, f) : create_fat(fs, raw, size, date, time, f);
}

const char *image_fs_delete(image_fs_t *fs, const image_file_t *f) {
    const uint8_t gone = 0xE5;
    if (f->dir) return "Mappa nem törölhető";
    if (fs->upm) {
        uint8_t e[12];
        memcpy(e, fs->img + f->at, 12);
        for (uint32_t i = 0; i < UPM_ENTRIES; i++) {
            if (upm_used(upm_entry(fs, i)) && upm_same(upm_entry(fs, i), e)) put(fs, UPM_DIR + i * 32, &gone, 1);
        }
        return NULL;
    }
    put(fs, f->at, &gone, 1);
    free_chain(fs, f->start);
    return NULL;
}

// VT-DOS boot sector: "VOL_ID", 0, then a random number (28 bits); it tells by
// this number that the disk was changed
#define VOL_ID_AT 64

void image_fs_new_id(image_fs_t *fs, uint32_t id) {
    if (fs->upm || memcmp(fs->img + VOL_ID_AT, "VOL_ID", 6) != 0) return;
    uint8_t b[4] = { (uint8_t)id & 0x7F, (uint8_t)(id >> 8) & 0x7F, (uint8_t)(id >> 16) & 0x7F, (uint8_t)(id >> 24) & 0x7F };
    put(fs, VOL_ID_AT + 7, b, 4);
}

void image_fs_blank_sector(bool upm, uint32_t lba, uint32_t id, uint8_t *dst) {
    if (upm) {
        memset(dst, 0xE5, 512);
        return;
    }
    memset(dst, lba >= 14 ? 0xE5 : 0, 512);
    if (lba == 0) {
        static const uint8_t boot[31] = {
            0xEB, 0xFE, 0x90, 'V', 'T', 'D', 'O', 'S', '1', '.', '2',
            0x00, 0x02, 2, 1, 0, 2, 112, 0, 0xA0, 0x05, 0xF9, 3, 0, 9, 0, 2, 0, 0, 0, 0xC9
        };
        memcpy(dst, boot, sizeof(boot));
        memcpy(dst + VOL_ID_AT, "VOL_ID", 6);
        for (int i = 0; i < 4; i++) dst[VOL_ID_AT + 7 + i] = (uint8_t)(id >> (8 * i)) & 0x7F;
    } else if (lba == 1 || lba == 4) {
        dst[0] = 0xF9;
        dst[1] = dst[2] = 0xFF;
    }
}
